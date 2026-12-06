/*
 * PhaseDSidechainTest.cpp - Phase D sidechain routing behaviour tests (#587)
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

//! SPEC-dynamic-routing.md v1.2 section 8.1, Phase D tests:
//!
//!  * tap-point semantics: the four tap points (pre-FX, pre-fader,
//!    post-fader, post-fader-no-gain) deliver distinct, analytically
//!    predictable sidechain signals;
//!  * sidechain ducking: a keyed receiver's gain follows the key channel;
//!  * parallel bus demo: two channels route through a shared bus whose
//!    native Compressor ducks on a sidechain send - no Peak Controller;
//!  * a parallel bus sums its inputs and runs them through its FX chain
//!    exactly once;
//!  * cycle-forming sidechain sends are rejected.
//!
//! Every measurement is printed as a flushed PARTD_EVIDENCE line so the
//! output can be pasted into PART-D-SIDECHAIN.md verbatim.
//!
//! Windows: one case - demoProjectBusWithNativeSidechainCompressor - needs the
//! native Compressor MODULE to load, which a Windows test host cannot do (see
//! testHostCanLoadPluginModules()); it QSKIPs there, with the reason. Every other
//! case in this file is DSP in this process and runs on every platform.

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <future>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "PhaseDMixerTestSupport.h"

#include "AudioDevice.h"
#include "AllocationProbe.h"
#include "AudioEngine.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "LfoController.h"
#include "Mixer.h"
#include "Plugin.h"

using namespace lmms;
using namespace partd;

namespace
{

EffectChain* chainOf(Mixer* mixer, int channel)
{
	return &mixer->mixerChannel(channel)->m_fxChain;
}

//! Mix a constant (DC) signal into a channel's input.
void feedDc(PeriodHarness& harness, int channel, float value)
{
	for (f_cnt_t f = 0; f < harness.fpp(); ++f)
	{
		harness.in()[f][0] = value;
		harness.in()[f][1] = value;
	}
	harness.feed(channel);
}

bool nearValue(float actual, float expected, float eps = 1.0e-6f)
{
	return std::fabs(actual - expected) <= eps;
}

//! Feed the listed channels with DC and render one period; returns the master mean level.
double renderFed(PeriodHarness& harness, std::initializer_list<std::pair<int, float>> feeds)
{
	for (const auto& feed : feeds) { feedDc(harness, feed.first, feed.second); }
	const std::vector<SampleFrame>& out = harness.render();
	return meanAbs(out, 0, static_cast<int>(harness.fpp()));
}

class CountingLfoController : public LfoController
{
public:
	explicit CountingLfoController(Model* parent = nullptr) : LfoController(parent) {}
	std::uint64_t updateCount() const { return m_updateCount.load(std::memory_order_relaxed); }
	const ValueBuffer& preparedBuffer() const { return m_valueBuffer; }

protected:
	void updateValueBuffer() override
	{
		m_updateCount.fetch_add(1, std::memory_order_relaxed);
		LfoController::updateValueBuffer();
	}

private:
	std::atomic<std::uint64_t> m_updateCount{0};
};

//! FNV-1a over the bit pattern of every frame: one changed bit anywhere changes the hash.
std::uint64_t frameBitsHash(const float* frames, f_cnt_t count)
{
	std::uint64_t hash = 1469598103934665603ULL;
	for (f_cnt_t f = 0; f < count; ++f)
	{
		const auto bits = std::bit_cast<std::uint32_t>(frames[f]);
		for (int shift = 0; shift < 32; shift += 8)
		{
			hash ^= (bits >> shift) & 0xFFu;
			hash *= 1099511628211ULL;
		}
	}
	return hash;
}

/*!
 * Windows: a test host cannot load a plugin MODULE library at runtime.
 *
 * Every plugin module links the zene executable, so an MSVC module's import
 * descriptor names zene.exe; the Windows loader then fails with
 * ERROR_MOD_NOT_FOUND (126) because the test host is not zene.exe. CI
 * (msvc-x64, QT_FORCE_STDERR_LOGGING=1) shows the loader error verbatim:
 *   QWARN : ... Cannot load library ...\plugins	ripleoscillator.dll:
 *           The specified module could not be found.
 * On Linux/macOS the module's undefined lmms symbols are bound from the
 * loading process's exported symbol table (the test target sets
 * ENABLE_EXPORTS), so the same load succeeds there. The product loads these
 * modules inside zene.exe, where the import resolves by construction: this
 * is a test-host limitation, not a product defect.
 */
constexpr auto testHostCanLoadPluginModules() -> bool
{
#ifdef Q_OS_WIN
	return false;
#else
	return true;
#endif
}

//! What the one Windows skip in this suite says: the proven mechanism, named once
//! (same words as AudioPluginTest.cpp and PluginPortsMigrationTest.cpp).
constexpr const char* PluginModuleHostSkipMessage =
	"this case loads the native Compressor MODULE, and a Windows test host cannot load "
	"plugin modules: plugin modules link the zene executable, so on Windows their import "
	"descriptor names zene.exe and a test host cannot satisfy it; the product loads them "
	"inside zene.exe where that resolves by construction (CI msvc-x64: QLibrary::load -> "
	"ERROR_MOD_NOT_FOUND, 126)";

} // namespace

class PhaseDSidechainTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// Isolate the native Compressor BEFORE the engine starts: the
		// plugin factory scans $LMMS_PLUGIN_DIR once, on first access, so
		// point it at a private directory holding just a link to the
		// compressor built by the normal build.
		//
		// The link is named after the built module's OWN file name
		// (libcompressor.so here, compressor.dll on Windows): the scan's
		// candidate filter is "lib*.so"/"*.dll" (PluginFactory.cpp:51-54), so
		// a name invented at this call site - the hardcoded "libcompressor.so"
		// this used to pass - is a file the scan never looks at on Windows,
		// and the fixture directory then holds no candidate at all. That is
		// what the msvc-x64 run reported: "plugin-scan: 0 file(s)" and
		// "The plugin \"compressor\" wasn't found or could not be loaded"
		// (job 103724228360, run 34757467632).
		const QString compressor = QString::fromUtf8(PART_D_COMPRESSOR_LIBRARY);
		QVERIFY2(QFile::exists(compressor), qPrintable(compressor));
		m_pluginDir = std::make_unique<QTemporaryDir>();
		QVERIFY2(m_pluginDir->isValid(), "could not create the plugin directory");
		const QString linkPath = m_pluginDir->path() + QLatin1Char('/')
			+ QFileInfo(compressor).fileName();
		QVERIFY2(QFile::link(compressor, linkPath),
			qPrintable(QStringLiteral("could not link %1 into the fixture plugin "
				"directory").arg(QFileInfo(compressor).fileName())));
		qputenv("LMMS_PLUGIN_DIR", m_pluginDir->path().toUtf8());

		initEngine();
		QVERIFY2(periodFrames() == 256, "frames per period is not 256");

		// The D3 gate is specified at 48 kHz / 256 frames. The test engine
		// defaults to 44.1 kHz; every sample-rate consumer reads
		// AudioEngine::outputSampleRate(), i.e. the device rate, so pinning
		// the dummy device pins the whole DSP path. Done before any effect
		// is instantiated so plugin coefficients are computed for 48 kHz.
		Engine::audioEngine()->audioDev()->setSampleRateForTesting(48000);
		QVERIFY2(Engine::audioEngine()->outputSampleRate() == 48000u,
			"the output sample rate did not follow the device rate");

		evidence("ENV sample_rate=%d frames_per_period=%d plugin_dir=%s",
			static_cast<int>(Engine::audioEngine()->outputSampleRate()),
			static_cast<int>(periodFrames()),
			m_pluginDir->path().toUtf8().constData());
	}

	void cleanupTestCase()
	{
		destroyEngine();
	}

	//! 8.1 tap points: pre-FX / pre-fader / post-fader / post-fader-no-gain
	//! must hand the receiver different, exactly predictable signals.
	void tapPointsDeliverDistinctSidechainSignals()
	{
		auto mixer = Engine::mixer();
		mixer->clear(); // each test builds its own graph from the master channel
		while (mixer->numChannels() < 6) { mixer->createChannel(); }

		// Sender: gain 2.0 in the FX chain, fader 0.25, input 0.5.
		const float input = 0.5f;
		const float fxGain = 2.0f;
		const float fader = 0.25f;

		mixer->mixerChannel(1)->m_volumeModel.setValue(fader);
		chainOf(mixer, 1)->appendEffect(new FixedGainEffect(chainOf(mixer, 1), fxGain, fxGain));

		auto* probePreFx = new TapProbeEffect(chainOf(mixer, 2));
		auto* probePreFader = new TapProbeEffect(chainOf(mixer, 3));
		auto* probePostFader = new TapProbeEffect(chainOf(mixer, 4));
		auto* probeNoGain = new TapProbeEffect(chainOf(mixer, 5));
		chainOf(mixer, 2)->appendEffect(probePreFx);
		chainOf(mixer, 3)->appendEffect(probePreFader);
		chainOf(mixer, 4)->appendEffect(probePostFader);
		chainOf(mixer, 5)->appendEffect(probeNoGain);

		QVERIFY(mixer->createSidechainSend(1, 2, 1.0f, SidechainTapPoint::PreFx) != nullptr);
		QVERIFY(mixer->createSidechainSend(1, 3, 1.0f, SidechainTapPoint::PreFader) != nullptr);
		// half send amount: post-fader applies it, post-fader-no-gain ignores it
		QVERIFY(mixer->createSidechainSend(1, 4, 0.5f, SidechainTapPoint::PostFader) != nullptr);
		QVERIFY(mixer->createSidechainSend(1, 5, 0.5f,
			SidechainTapPoint::PostFaderNoGain) != nullptr);

		PeriodHarness harness(mixer);
		feedDc(harness, 1, input);
		// Receivers get a small input so their FX chains are awake and their
		// probes run; the probe reads the sidechain, not the audio.
		for (int ch = 2; ch <= 5; ++ch) { feedDc(harness, ch, 0.1f); }
		harness.render();

		const float expectPreFx = input;
		const float expectPreFader = input * fxGain;
		const float expectPostFader = input * fxGain * fader * 0.5f; // send amount applied
		const float expectNoGain = input * fxGain * fader; // send amount ignored

		QVERIFY2(probePreFx->sawSidechain(), "pre-FX receiver saw no sidechain");
		QVERIFY2(probePreFader->sawSidechain(), "pre-fader receiver saw no sidechain");
		QVERIFY2(probePostFader->sawSidechain(), "post-fader receiver saw no sidechain");
		QVERIFY2(probeNoGain->sawSidechain(), "post-fader-no-gain receiver saw no sidechain");

		QVERIFY2(nearValue(probePreFx->firstL(), expectPreFx),
			qPrintable(QString("pre-FX tap %1 != %2")
				.arg(probePreFx->firstL()).arg(expectPreFx)));
		QVERIFY2(nearValue(probePreFader->firstL(), expectPreFader),
			qPrintable(QString("pre-fader tap %1 != %2")
				.arg(probePreFader->firstL()).arg(expectPreFader)));
		QVERIFY2(nearValue(probePostFader->firstL(), expectPostFader),
			qPrintable(QString("post-fader tap %1 != %2")
				.arg(probePostFader->firstL()).arg(expectPostFader)));
		QVERIFY2(nearValue(probeNoGain->firstL(), expectNoGain),
			qPrintable(QString("post-fader-no-gain tap %1 != %2 (amount must be ignored)")
				.arg(probeNoGain->firstL()).arg(expectNoGain)));

		evidence("TAP_POINT input=%.4f fx=%.2f fader=%.2f "
			"pre_fx=%.6f(expect %.6f) pre_fader=%.6f(expect %.6f) "
			"post_fader=%.6f(expect %.6f) post_fader_no_gain=%.6f(expect %.6f)",
			input, fxGain, fader,
			probePreFx->firstL(), expectPreFx,
			probePreFader->firstL(), expectPreFader,
			probePostFader->firstL(), expectPostFader,
			probeNoGain->firstL(), expectNoGain);
	}

	//! Luna cluster 5156: sumSidechainInputs() read the amount with
	//! amount()->value() and applied that one scalar to every frame of the
	//! period, so an automated sidechain send lost its curve. A regular send
	//! multiplies with the amount's ValueBuffer (Mixer.cpp doProcessing).
	//! Driven directly: publish a sample-exact ramp on the amount, write the
	//! sender's tap, sum, and read the receiver's sidechain buffer.
	void anAutomatedSidechainAmountIsAppliedPerFrame()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		MixerChannel* sender = mixer->mixerChannel(1);
		MixerChannel* receiver = mixer->mixerChannel(2);
		MixerSidechainRoute* route = mixer->createSidechainSend(1, 2, 0.0f,
			SidechainTapPoint::PreFader);
		QVERIFY(route != nullptr);

		const f_cnt_t fpp = periodFrames();
		// The sender's signal: a constant 1.0, so the summed buffer IS the
		// per-frame amount curve.
		for (f_cnt_t f = 0; f < fpp; ++f) { sender->m_buffer[f] = SampleFrame(1.f, 1.f); }
		sender->writeSidechainTaps(SidechainTapPoint::PreFader, fpp);

		// A sample-exact ramp 0 -> 1 over this period, published the way the
		// automation evaluation publishes it (the model's own fixed-capacity
		// AutomationRamp; valueBuffer() then hands the audio path the curve).
		FloatModel* amount = route->amount();
		amount->setValue(1.0f);
		AutomationRamp ramp;
		QVERIFY(ramp.addKnot(0, 0.0f));
		QVERIFY(ramp.addKnot(fpp - 1, 1.0f));
		amount->publishAutomationRamp(ramp);
		QVERIFY(amount->valueBuffer() != nullptr);

		receiver->sumSidechainInputs(fpp);

		const float* summed = receiver->m_sidechainBuffer.buffer(0).data();
		QVERIFY2(summed[0] < 0.05f,
			qPrintable(QString("first frame %1 is not near the ramp start").arg(summed[0])));
		QVERIFY2(summed[fpp - 1] > 0.95f,
			qPrintable(QString("last frame %1 is not near the ramp end (5156)")
				.arg(summed[fpp - 1])));
		// A constant-per-block sum would make every frame identical.
		QVERIFY2(std::fabs(summed[0] - summed[fpp - 1]) > 0.5f,
			"the sidechain amount was applied as one value for the whole block (5156)");
	}

	//! The audio-path sum of a published-ramp amount allocates nothing, and the
	//! summed curve is right with nothing computed for the amount beforehand.
	//! The read goes through valueBuffer(), which takes the model's mutex; that
	//! lock is the mixer-wide realtime item tracked as cluster 2647, not
	//! something this test can see.
	void theAutomatedSidechainPathAllocatesNothing()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		MixerChannel* sender = mixer->mixerChannel(1);
		MixerChannel* receiver = mixer->mixerChannel(2);
		MixerSidechainRoute* route = mixer->createSidechainSend(1, 2, 0.0f,
			SidechainTapPoint::PreFader);
		QVERIFY(route != nullptr);

		const f_cnt_t fpp = periodFrames();
		for (f_cnt_t f = 0; f < fpp; ++f) { sender->m_buffer[f] = SampleFrame(1.f, 1.f); }
		sender->writeSidechainTaps(SidechainTapPoint::PreFader, fpp);

		FloatModel* amount = route->amount();
		amount->setValue(1.0f);
		AutomationRamp ramp;
		QVERIFY(ramp.addKnot(0, 0.0f));
		QVERIFY(ramp.addKnot(fpp - 1, 1.0f));
		amount->publishAutomationRamp(ramp);

		test::resetAllocationCount();
		test::tlCountAllocations = true;
		receiver->sumSidechainInputs(fpp);
		test::tlCountAllocations = false;
		QCOMPARE(static_cast<unsigned long long>(test::tlAllocationCount), 0ULL);

		const float* summed = receiver->m_sidechainBuffer.buffer(0).data();
		QVERIFY2(summed[0] < 0.05f,
			qPrintable(QString("first frame %1 is not near the ramp start").arg(summed[0])));
		QVERIFY2(summed[fpp - 1] > 0.95f,
			qPrintable(QString("last frame %1 is not near the ramp end").arg(summed[fpp - 1])));
	}

	//! A sidechain amount that is NOT a published ramp keeps the per-frame
	//! valueBuffer() behaviour the amount has everywhere else: a controller
	//! drives it sample-exact (an LFO here), and the sum must vary across the
	//! period. The scalar value() path would hold it constant.
	void aControllerDrivenAmountVariesPerFrame()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		MixerChannel* sender = mixer->mixerChannel(1);
		MixerChannel* receiver = mixer->mixerChannel(2);
		MixerSidechainRoute* route = mixer->createSidechainSend(1, 2, 0.0f,
			SidechainTapPoint::PreFader);
		QVERIFY(route != nullptr);

		const f_cnt_t fpp = periodFrames();
		for (f_cnt_t f = 0; f < fpp; ++f) { sender->m_buffer[f] = SampleFrame(1.f, 1.f); }
		sender->writeSidechainTaps(SidechainTapPoint::PreFader, fpp);

		// The LFO drives the amount; the model's own value is left alone.
		auto* lfo = new LfoController(nullptr);
		route->amount()->setControllerConnection(new ControllerConnection(lfo));
		route->amount()->setUseControllerValue(true);
		// End a period, as the engine does, so the LFO's buffer is refilled
		// for this period rather than left at its constructor fill.
		Controller::triggerFrameCounter();
		AutomatableModel::incrementPeriodCounter();

		receiver->sumSidechainInputs(fpp);
		const float* summed = receiver->m_sidechainBuffer.buffer(0).data();
		const float spread = std::fabs(summed[fpp - 1] - summed[0]);
		QVERIFY2(spread > 1e-3f,
			qPrintable(QString("a controller-driven amount was constant across the period (spread %1)").arg(spread)));
		route->amount()->setControllerConnection(nullptr);
	}

	//! A manually changed amount is interpolated across the period by
	//! valueBuffer() (old value to new value), with no ramp and no controller.
	void aManuallyChangedAmountInterpolatesAcrossThePeriod()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		MixerChannel* sender = mixer->mixerChannel(1);
		MixerChannel* receiver = mixer->mixerChannel(2);
		MixerSidechainRoute* route = mixer->createSidechainSend(1, 2, 0.0f,
			SidechainTapPoint::PreFader);
		QVERIFY(route != nullptr);

		const f_cnt_t fpp = periodFrames();
		for (f_cnt_t f = 0; f < fpp; ++f) { sender->m_buffer[f] = SampleFrame(1.f, 1.f); }
		sender->writeSidechainTaps(SidechainTapPoint::PreFader, fpp);

		route->amount()->setValue(0.0f);
		route->amount()->setValue(1.0f);
		receiver->sumSidechainInputs(fpp);

		const float* summed = receiver->m_sidechainBuffer.buffer(0).data();
		QVERIFY2(summed[0] < 0.5f,
			qPrintable(QString("the first frame %1 is not near the old amount 0").arg(summed[0])));
		QVERIFY2(summed[fpp - 1] > 0.5f,
			qPrintable(QString("the last frame %1 is not near the new amount 1").arg(summed[fpp - 1])));
	}

	//! Before/after evidence for the sidechain amount read (review f1a74cc54). For
	//! each source valueBuffer() honours - a published ramp, a sample-exact LFO
	//! controller, a manual change - the summed sidechain buffer must equal an
	//! identically configured model's own valueBuffer(), frame for frame, and its
	//! bit pattern is printed as a hash. Run the binary before and after a change
	//! to the read: the PARTD_SIDECHAIN_AMOUNT lines must be identical.
	void theSidechainAmountIsUnchangedForEverySource()
	{
		enum class Source { Ramp, Controller, Manual };
		const struct
		{
			const char* name;
			Source source;
		} cases[] = {{"ramp", Source::Ramp}, {"controller", Source::Controller}, {"manual", Source::Manual}};
		constexpr std::uint64_t rampHash = 0x323a07fa3203dfb1ULL;
		constexpr std::uint64_t controllerHash = 0x37f34ff56c876b74ULL;
		constexpr std::uint64_t manualHash = 0x7fad6c72da607ddeULL;

		for (const auto& testCase : cases)
		{
			auto mixer = Engine::mixer();
			mixer->clear();
			while (mixer->numChannels() < 3) { mixer->createChannel(); }

			MixerChannel* sender = mixer->mixerChannel(1);
			MixerChannel* receiver = mixer->mixerChannel(2);
			MixerSidechainRoute* route = mixer->createSidechainSend(1, 2, 0.0f,
				SidechainTapPoint::PreFader);
			QVERIFY(route != nullptr);

			const f_cnt_t fpp = periodFrames();
			for (f_cnt_t f = 0; f < fpp; ++f) { sender->m_buffer[f] = SampleFrame(1.f, 1.f); }
			sender->writeSidechainTaps(SidechainTapPoint::PreFader, fpp);

			// The reference is an identically configured model read through valueBuffer().
			FloatModel reference(0.0f, 0.0f, 1.0f, 0.001f);
			FloatModel* amount = route->amount();
			LfoController* lfo = nullptr;
			if (testCase.source == Source::Ramp)
			{
				amount->setValue(1.0f);
				reference.setValue(1.0f);
			}
			else if (testCase.source == Source::Controller)
			{
				lfo = new LfoController(nullptr);
				amount->setControllerConnection(new ControllerConnection(lfo));
				amount->setUseControllerValue(true);
				reference.setControllerConnection(new ControllerConnection(lfo));
				reference.setUseControllerValue(true);
			}
			else
			{
				amount->setValue(0.0f);
				amount->setValue(1.0f);
				reference.setValue(0.0f);
				reference.setValue(1.0f);
			}
			// A new period: a published ramp is stamped with the period it was published in.
			Controller::triggerFrameCounter();
			AutomatableModel::incrementPeriodCounter();
			if (testCase.source == Source::Ramp)
			{
				AutomationRamp ramp;
				QVERIFY(ramp.addKnot(0, 0.0f));
				QVERIFY(ramp.addKnot(fpp - 1, 1.0f));
				amount->publishAutomationRamp(ramp);
				reference.publishAutomationRamp(ramp);
			}

			receiver->sumSidechainInputs(fpp);
			const ValueBuffer* expected = reference.valueBuffer();
			QVERIFY2(expected != nullptr,
				qPrintable(QString("the reference %1 amount has no sample-exact data").arg(testCase.name)));
			const float* summed = receiver->m_sidechainBuffer.buffer(0).data();
			for (f_cnt_t f = 0; f < fpp; ++f)
			{
				QVERIFY2(std::bit_cast<std::uint32_t>(summed[f])
						== std::bit_cast<std::uint32_t>(expected->values()[f]),
					qPrintable(QString("%1: frame %2 is %3, the amount's valueBuffer() says %4")
						.arg(testCase.name).arg(f).arg(summed[f]).arg(expected->values()[f])));
			}
			const std::uint64_t hash = frameBitsHash(summed, fpp);
			const std::uint64_t expectedHash = testCase.source == Source::Ramp ? rampHash
				: testCase.source == Source::Controller ? controllerHash : manualHash;
			QCOMPARE(hash, expectedHash);
			evidence("PARTD_SIDECHAIN_AMOUNT source=%s fnv1a=%016llx first=%.9g last=%.9g",
				testCase.name, static_cast<unsigned long long>(hash),
				static_cast<double>(summed[0]), static_cast<double>(summed[fpp - 1]));

			amount->setControllerConnection(nullptr);
			reference.setControllerConnection(nullptr);
		}
	}

	//! The sidechain amount's read takes no lock (review f1a74cc54, cluster 2647).
	//! Another thread holds the amount's valueBuffer() mutex for the whole sum, and
	//! the sum must still finish. A read through valueBuffer() waits behind that
	//! mutex, so this is a BLOCKING probe rather than a static reading: the mutex is
	//! reached through the friend access the header grants this class.
	void theSidechainAmountReadTakesNoLock()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		MixerChannel* sender = mixer->mixerChannel(1);
		MixerChannel* receiver = mixer->mixerChannel(2);
		MixerSidechainRoute* route = mixer->createSidechainSend(1, 2, 0.0f,
			SidechainTapPoint::PreFader);
		QVERIFY(route != nullptr);

		const f_cnt_t fpp = periodFrames();
		for (f_cnt_t f = 0; f < fpp; ++f) { sender->m_buffer[f] = SampleFrame(1.f, 1.f); }
		sender->writeSidechainTaps(SidechainTapPoint::PreFader, fpp);

		FloatModel* amount = route->amount();
		amount->setValue(1.0f);
		AutomationRamp ramp;
		QVERIFY(ramp.addKnot(0, 0.0f));
		QVERIFY(ramp.addKnot(fpp - 1, 1.0f));
		amount->publishAutomationRamp(ramp);

		QMutex& mutex = static_cast<AutomatableModel*>(amount)->m_valueBufferMutex;
		std::promise<void> holding;
		std::promise<void> release;
		std::shared_future<void> released = release.get_future().share();
		std::thread holder([&mutex, &holding, released]
		{
			const QMutexLocker held(&mutex);
			holding.set_value();
			released.wait();
		});
		holding.get_future().wait();

		std::promise<void> summed;
		std::future<void> done = summed.get_future();
		std::thread summing([receiver, fpp, &summed]
		{
			receiver->sumSidechainInputs(fpp);
			summed.set_value();
		});
		const bool completed = done.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
		release.set_value();
		holder.join();
		summing.join();
		QVERIFY2(completed, "the sidechain sum waited on the amount's valueBuffer() mutex (cluster 2647)");

		const float* out = receiver->m_sidechainBuffer.buffer(0).data();
		QVERIFY2(out[0] < 0.05f,
			qPrintable(QString("first frame %1 is not near the ramp start").arg(out[0])));
		QVERIFY2(out[fpp - 1] > 0.95f,
			qPrintable(QString("last frame %1 is not near the ramp end").arg(out[fpp - 1])));
	}

	//! The fader lookup on a mixer job must not wait for the old per-model mutex.
	void mixerFaderBufferLookupDoesNotWaitOnCacheLock()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 2) { mixer->createChannel(); }
		MixerChannel* const source = mixer->mixerChannel(1);
		PeriodHarness harness(mixer);
		feedDc(harness, 1, 0.25f);
		harness.render();
		feedDc(harness, 1, 0.25f);

		std::uint64_t allocations = 0;
		const bool completed = renderCompletesWhileCacheMutexHeld(&source->m_volumeModel,
			harness, &allocations);
		QVERIFY2(completed, "the mixer fader valueBuffer lookup waited on m_valueBufferMutex");
		QCOMPARE(allocations, std::uint64_t{0});
	}

	//! The test effect calls valueBuffer() on its own parameter from the mixer
	//! worker; that prepared lookup must neither wait nor allocate.
	void pluginParameterBufferLookupDoesNotWaitOrAllocate()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 2) { mixer->createChannel(); }
		EffectChain* const chain = chainOf(mixer, 1);
		const std::uint64_t registeredBefore = Engine::audioEngine()->registeredAutomatableModelCount();
		auto* const effect = new ParameterGainProbeEffect(chain);
		chain->appendEffect(effect);
		QVERIFY(Engine::audioEngine()->registeredAutomatableModelCount() > registeredBefore);
		PeriodHarness harness(mixer);
		feedDc(harness, 1, 0.25f);
		harness.render();
		feedDc(harness, 1, 0.25f);

		std::uint64_t allocations = 0;
		const bool completed = renderCompletesWhileCacheMutexHeld(&effect->gainModel(),
			harness, &allocations);
		QVERIFY2(completed, "the plug-in parameter valueBuffer lookup waited on m_valueBufferMutex");
		QCOMPARE(allocations, std::uint64_t{0});
		QVERIFY(effect->valueBufferCalls() > 0);
		QCOMPARE(effect->valueBufferAllocations(), std::uint64_t{0});
	}

	//! A missing registry slot must be reported rather than evaluated as a fallback.
	void unregisteredModelBufferRequestIsReported()
	{
		FloatModel model(0.25f, 0.0f, 1.0f, 0.001f);
		AudioEngine* const engine = Engine::audioEngine();
		const std::uint64_t before = engine->unregisteredAutomatableBufferRequests();
		engine->unregisterAutomatableModel(&model);
		QVERIFY(model.valueBuffer() == nullptr);
		QCOMPARE(engine->unregisteredAutomatableBufferRequests(), before + 1);
		QVERIFY(engine->registerAutomatableModel(&model));
	}

	//! One LFO and a linked pair of mixer controls are read by separate mixer
	//! jobs. The output hash and update count form the before/after render proof.
	void oneLfoDrivesLinkedControlsOnParallelMixerJobs()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		FloatModel* const first = &mixer->mixerChannel(1)->m_volumeModel;
		FloatModel* const second = &mixer->mixerChannel(2)->m_volumeModel;
		first->setValue(0.5f);
		second->setValue(0.5f);
		first->linkToModel(second);
		auto* const lfo = new CountingLfoController(nullptr);
		first->setControllerConnection(new ControllerConnection(lfo));
		second->setControllerConnection(new ControllerConnection(lfo));
		first->setUseControllerValue(true);
		second->setUseControllerValue(true);

		PeriodHarness harness(mixer);
		const std::uint64_t updatesBefore = lfo->updateCount();
		AudioEngine* const engine = Engine::audioEngine();
		const std::uint64_t modelMissesBefore = engine->unpreparedAutomatableBufferRequests();
		const std::uint64_t controllerMissesBefore = engine->unpreparedControllerBufferRequests();
		feedDc(harness, 1, 0.25f);
		feedDc(harness, 2, 0.5f);
		const std::vector<SampleFrame> output = harness.render();
		const std::uint64_t updates = lfo->updateCount() - updatesBefore;
		QCOMPARE(updates, std::uint64_t{1});
		QCOMPARE(engine->unpreparedAutomatableBufferRequests(), modelMissesBefore);
		QCOMPARE(engine->unpreparedControllerBufferRequests(), controllerMissesBefore);
		QVERIFY(meanAbs(output, 0, harness.fpp()) > 0.0);
		const ValueBuffer& serialLfo = lfo->preparedBuffer();
		for (f_cnt_t frame = 0; frame < harness.fpp(); ++frame)
		{
			const float gain = serialLfo.values()[frame] * 2.0f;
			const float expected = 0.25f * gain + 0.5f * gain;
			QCOMPARE(std::bit_cast<std::uint32_t>(output[frame][0]),
				std::bit_cast<std::uint32_t>(expected));
			QCOMPARE(std::bit_cast<std::uint32_t>(output[frame][1]),
				std::bit_cast<std::uint32_t>(expected));
		}
		const QByteArray hash = sha256(output);
		QCOMPARE(hash, QByteArray("e5e6ba72936e7367bc138608fd1ff1768562759a14f6935cb274aafa50e8708e"));
		evidence("AUTOMATION_PREPASS_SHARED_LFO sha256=%s updates=%llu first=%.9g last=%.9g",
			hash.constData(), static_cast<unsigned long long>(updates),
			static_cast<double>(output.front()[0]), static_cast<double>(output.back()[0]));

		first->setControllerConnection(nullptr);
		second->setControllerConnection(nullptr);
	}

	//! BUG 7 (cluster new-p17-44): a controller buffer the serial prepass has not
	//! stamped for the current period is answered with null and counted, never
	//! dereferenced, and the model that would have read it is answered with the
	//! controller's last published scalar. The period stamps are moved by hand,
	//! so the test has no clock, no sleep and the same result on every run.
	void unpreparedControllerBufferRequestIsNullAndReported()
	{
		AudioEngine* const engine = Engine::audioEngine();
		FloatModel gain(0.75f, 0.0f, 1.0f, 0.001f);
		auto* const lfo = new LfoController(nullptr);
		gain.setControllerConnection(new ControllerConnection(lfo));
		gain.setUseControllerValue(true);

		// The control side reads once while the controller's buffer still covers
		// the period. That publishes m_currentValue, which is what an unprepared
		// worker read is answered with instead of a buffer.
		const float publishedBefore = gain.value();
		QVERIFY(publishedBefore >= 0.0f && publishedBefore <= 1.0f);

		// The next period, without the serial prepass: the controller is
		// unstamped, which is the state the finding describes.
		Controller::triggerFrameCounter();

		const std::uint64_t controllerBefore = engine->unpreparedControllerBufferRequests();
		const std::uint64_t modelBefore = engine->unpreparedAutomatableBufferRequests();
		bool workerRan = false;
		bool workerIsRenderThread = true;
		float workerValue = -1.0f;
		std::uint64_t missesAfterValue = 0;
		std::uint64_t missesAfterBuffer = 0;
		const ValueBuffer* workerControllerBuffer = nullptr;
		const ValueBuffer* workerModelBuffer = nullptr;
		std::thread worker([&]
		{
			// The shape of a mixer job: realtime, and not the render thread that
			// owns the serial prepass.
			const RealtimeScope realtime;
			workerIsRenderThread = engine->isRenderThread();
			workerValue = gain.value();
			missesAfterValue = engine->unpreparedControllerBufferRequests();
			workerControllerBuffer = gain.controllerConnection()->valueBuffer();
			missesAfterBuffer = engine->unpreparedControllerBufferRequests();
			workerModelBuffer = gain.valueBuffer();
			workerRan = true;
		});
		worker.join();

		QVERIFY(workerRan);
		QVERIFY(!workerIsRenderThread);
		// No buffer to a caller that has not been prepared for; the scalar the
		// serial pass published is the fallback, not an uninitialised read.
		QCOMPARE(workerControllerBuffer, static_cast<const ValueBuffer*>(nullptr));
		QCOMPARE(workerModelBuffer, static_cast<const ValueBuffer*>(nullptr));
		QCOMPARE(std::bit_cast<std::uint32_t>(workerValue), std::bit_cast<std::uint32_t>(publishedBefore));
		// Each request is reported where the engine publishes it, so a missed
		// preparation is visible instead of silent.
		QCOMPARE(missesAfterValue, controllerBefore + 1);
		QCOMPARE(missesAfterBuffer, controllerBefore + 2);
		QCOMPARE(engine->unpreparedAutomatableBufferRequests(), modelBefore + 1);

		// The serial prepass is what makes the same request answerable: after it
		// both buffers cover the whole period and nothing is counted.
		gain.prepareValueBufferForRender();
		const std::uint64_t controllerAfterPrepass = engine->unpreparedControllerBufferRequests();
		const ValueBuffer* const preparedControllerBuffer = gain.controllerConnection()->valueBuffer();
		QVERIFY(preparedControllerBuffer != nullptr);
		QCOMPARE(preparedControllerBuffer->length(),
			static_cast<int>(Engine::audioEngine()->framesPerPeriod()));
		QVERIFY(gain.valueBuffer() != nullptr);
		QCOMPARE(engine->unpreparedControllerBufferRequests(), controllerAfterPrepass);
		evidence("BUG7_UNPREPARED_CONTROLLER_BUFFER reported=%llu fallback=%.6f prepared_length=%d",
			static_cast<unsigned long long>(missesAfterBuffer - controllerBefore),
			static_cast<double>(workerValue), preparedControllerBuffer->length());

		gain.setControllerConnection(nullptr);
		delete lfo;
	}

	//! A repeated old/new pair still uses the immediately previous setter value
	//! as its ramp start, for both members of a linked ring.
	void linkedModelsRetainTheImmediatelyPreviousRampStart()
	{
		FloatModel first(0.0f, 0.0f, 1.0f, 0.001f);
		FloatModel second(0.0f, 0.0f, 1.0f, 0.001f);
		first.linkToModel(&second);
		first.setValue(1.0f);
		first.setValue(0.0f);
		first.setValue(1.0f);
		AutomatableModel::incrementPeriodCounter();

		const ValueBuffer* const firstBuffer = first.valueBuffer();
		const ValueBuffer* const secondBuffer = second.valueBuffer();
		QVERIFY(firstBuffer != nullptr);
		QVERIFY(secondBuffer != nullptr);
		QCOMPARE(firstBuffer->values()[0], 0.0f);
		QCOMPARE(firstBuffer->values()[firstBuffer->length() - 1],
			static_cast<float>(firstBuffer->length() - 1) / firstBuffer->length());
		ValueBuffer expected(static_cast<int>(firstBuffer->length()));
		expected.interpolate(0.0f, 1.0f);
		for (int frame = 0; frame < firstBuffer->length(); ++frame)
		{
			QCOMPARE(std::bit_cast<std::uint32_t>(firstBuffer->values()[frame]),
				std::bit_cast<std::uint32_t>(expected.values()[frame]));
			QCOMPARE(std::bit_cast<std::uint32_t>(firstBuffer->values()[frame]),
				std::bit_cast<std::uint32_t>(secondBuffer->values()[frame]));
		}
		evidence("AUTOMATION_PREPASS_LINKED_RAMP fnv1a=%016llx",
			static_cast<unsigned long long>(frameBitsHash(firstBuffer->values(),
				static_cast<f_cnt_t>(firstBuffer->length()))));
	}

	//! A control-side cache cannot hide a value or ramp published before the
	//! render owner's registry pass for the same period.
	void controlPreparedCacheRefreshesAfterPublishedChanges()
	{
		FloatModel model(0.0f, 0.0f, 1.0f, 0.001f);
		QVERIFY(model.valueBuffer() == nullptr);

		model.setValue(1.0f);
		AutomationRamp ramp;
		QVERIFY(ramp.addKnot(0, 0.0f));
		QVERIFY(ramp.addKnot(periodFrames() - 1, 1.0f));
		model.publishAutomationRamp(ramp);
		model.prepareValueBufferForRender();

		const ValueBuffer* const refreshed = model.valueBuffer();
		QVERIFY(refreshed != nullptr);
		QCOMPARE(refreshed->values()[0], 0.0f);
		QCOMPARE(refreshed->values()[refreshed->length() - 1], 1.0f);
	}

	//! 8.1 ducking: the receiver's gain follows the key channel. The ducker
	//! is deterministic (gain = 1 / (1 + amount * |key|)), so the measured
	//! level ratio has a closed-form expectation.
	void duckingFollowsTheSidechainKey()
	{
		auto mixer = Engine::mixer();
		mixer->clear(); // each test builds its own graph from the master channel
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		// Channel 1 = key, channel 2 = target.
		mixer->channelSendModel(1, 0)->setValue(0.0f); // key is not audible
		auto* duck = new KeyedDuckEffect(chainOf(mixer, 2), 8.0f);
		chainOf(mixer, 2)->appendEffect(duck);
		QVERIFY(mixer->createSidechainSend(1, 2, 1.0f,
			SidechainTapPoint::PostFader) != nullptr);

		const float target = 0.5f;
		const float key = 0.5f;
		const float expectedGain = 1.0f / (1.0f + 8.0f * key); // 0.2

		PeriodHarness harness(mixer);

		duck->resetStats();
		feedDc(harness, 1, 0.0f);
		feedDc(harness, 2, target);
		const double openLevel = meanAbs(harness.render(), 0, harness.fpp());
		QVERIFY2(duck->keyedBlocks() == 0, "ducker keyed while the key was silent");
		QVERIFY2(nearValue(static_cast<float>(openLevel), target, 1.0e-6f),
			"unkeyed target is not transparent");

		duck->resetStats();
		feedDc(harness, 1, key);
		feedDc(harness, 2, target);
		const double duckedLevel = meanAbs(harness.render(), 0, harness.fpp());

		QVERIFY2(duck->keyedBlocks() > 0, "ducker was not keyed by the key channel");
		QVERIFY2(nearValue(duck->lastKeyPeak(), key, 1.0e-6f),
			"the key peak seen by the ducker does not match the key channel");

		const double ratio = duckedLevel / openLevel;
		QVERIFY2(std::fabs(ratio - expectedGain) < 1.0e-3,
			qPrintable(QString("ducked/open = %1, expected %2")
				.arg(ratio).arg(expectedGain)));

		evidence("DUCKING target=%.4f key=%.4f open=%.6f ducked=%.6f "
			"ratio=%.6f(expect %.6f) drop_db=%.2f key_peak=%.4f keyed_blocks=%d",
			target, key, openLevel, duckedLevel, ratio, expectedGain,
			toDb(ratio), duck->lastKeyPeak(), duck->keyedBlocks());
	}

	//! 8.1 parallel bus: a bus sums its (pre-fader) inputs and runs the sum
	//! through its FX chain exactly once. Sender faders must not matter.
	void parallelBusSumsInputsThroughItsFxChain()
	{
		auto mixer = Engine::mixer();
		mixer->clear(); // each test builds its own graph from the master channel
		while (mixer->numChannels() < 4) { mixer->createChannel(); }

		const int bus = mixer->createBusChannel();
		QVERIFY2(mixer->isBusChannel(bus), "createBusChannel did not mark a bus");

		// Both sources reach the bus only - not the master directly.
		mixer->channelSendModel(1, 0)->setValue(0.0f);
		mixer->channelSendModel(2, 0)->setValue(0.0f);
		QVERIFY(mixer->createChannelSend(1, bus, 1.0f) != nullptr);
		QVERIFY(mixer->createChannelSend(2, bus, 1.0f) != nullptr);

		// Faders differ wildly and must not affect the pre-fader bus input.
		mixer->mixerChannel(1)->m_volumeModel.setValue(4.0f);
		mixer->mixerChannel(2)->m_volumeModel.setValue(0.1f);

		const float busGainL = 0.5f;
		const float busGainR = 0.25f;
		chainOf(mixer, bus)->appendEffect(
			new FixedGainEffect(chainOf(mixer, bus), busGainL, busGainR));

		const float inA = 0.5f;
		const float inB = 0.25f;
		PeriodHarness harness(mixer);
		feedDc(harness, 1, inA);
		feedDc(harness, 2, inB);
		const std::vector<SampleFrame> out = harness.render();

		const float expectL = (inA + inB) * busGainL;
		const float expectR = (inA + inB) * busGainR;
		QVERIFY2(nearValue(out[0][0], expectL),
			qPrintable(QString("bus L %1 != %2").arg(out[0][0]).arg(expectL)));
		QVERIFY2(nearValue(out[0][1], expectR),
			qPrintable(QString("bus R %1 != %2").arg(out[0][1]).arg(expectR)));

		evidence("PARALLEL_BUS bus=%d inA=%.4f inB=%.4f gainL=%.2f gainR=%.2f "
			"outL=%.6f(expect %.6f) outR=%.6f(expect %.6f)",
			bus, inA, inB, busGainL, busGainR,
			out[0][0], expectL, out[0][1], expectR);
	}

	//! 8.1 demo project: two channels through a shared bus with the native
	//! sidechain Compressor keyed from a third channel - no Peak Controller.
	//! The bus must be transparent without a key and duck hard with one.
	void demoProjectBusWithNativeSidechainCompressor()
	{
		// The subject here is the native Compressor MODULE, loaded through the
		// ordinary plugin factory - and that load is the one thing a Windows
		// test host cannot do (see testHostCanLoadPluginModules()). Skip, with
		// the reason, rather than fail at the load; every other case in this
		// file runs on every platform.
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		auto mixer = Engine::mixer();
		mixer->clear(); // each test builds its own graph from the master channel
		while (mixer->numChannels() < 5) { mixer->createChannel(); }

		const int bus = mixer->createBusChannel();
		QVERIFY2(mixer->isBusChannel(bus), "createBusChannel did not mark a bus");

		// Channels: 1 = kick (key only), 2 = bass, 3 = pad.
		mixer->channelSendModel(1, 0)->setValue(0.0f); // key is not audible
		mixer->channelSendModel(2, 0)->setValue(0.0f); // bass -> bus only
		mixer->channelSendModel(3, 0)->setValue(0.0f); // pad  -> bus only
		QVERIFY(mixer->createChannelSend(2, bus, 1.0f) != nullptr);
		QVERIFY(mixer->createChannelSend(3, bus, 1.0f) != nullptr);

		// The sidechain send that keys the bus compressor.
		auto* sc = mixer->createSidechainSend(1, bus, 1.0f,
			SidechainTapPoint::PostFader);
		QVERIFY2(sc != nullptr, "could not create the kick -> bus sidechain send");

		// The native Compressor, loaded through the normal plugin factory.
		EffectChain* busChain = chainOf(mixer, bus);
		Effect* compressor = Effect::instantiate("compressor", busChain, nullptr);
		QVERIFY2(compressor != nullptr,
			"native Compressor plugin could not be instantiated");
		QVERIFY(compressor->descriptor() != nullptr);
		const QString effectName = QString::fromUtf8(compressor->descriptor()->name);
		QCOMPARE(effectName, QString("compressor"));
		QVERIFY2(!effectName.contains("peak", Qt::CaseInsensitive),
			"the demo bus must not use a Peak Controller");
		busChain->appendEffect(compressor);

		// Configure the compressor through its normal XML path: a hard-knee,
		// fast peak compressor with a low threshold.
		{
			QDomDocument doc;
			QDomElement effect = doc.createElement("effect");
			effect.setAttribute("on", "1");
			effect.setAttribute("wet", "1");
			QDomElement controls = doc.createElement("CompressorControls");
			controls.setAttribute("threshold", "-20");
			controls.setAttribute("ratio", "20");
			controls.setAttribute("attack", "1");
			controls.setAttribute("release", "50");
			controls.setAttribute("knee", "0");
			controls.setAttribute("peakmode", "1");
			controls.setAttribute("rms", "1");
			controls.setAttribute("autoMakeup", "0");
			controls.setAttribute("outGain", "0");
			effect.appendChild(controls);
			compressor->restoreState(effect);
		}

		const float bass = 0.02f;
		const float pad = 0.01f;
		const float kick = 0.5f;
		// The native Compressor applies a hard-coded 0.999 output gain
		// (plugins/Compressor/Compressor.cpp calcOutGain(): "0.999 is
		// needed to keep the values from crossing the threshold all the
		// time ... and is kept across all modes for consistency", upstream
		// 459948f8cd), so an otherwise-transparent pass measures
		// program * 0.999, not program.
		const float program = (bass + pad) * 0.999f;

		PeriodHarness harness(mixer);

		// Phase A: no kick. The program is below the threshold, so the
		// compressor must be transparent.
		double openLevel = 0.0;
		for (int p = 0; p < 8; ++p)
		{
			feedDc(harness, 1, 0.0f);
			feedDc(harness, 2, bass);
			feedDc(harness, 3, pad);
			const std::vector<SampleFrame> out = harness.render();
			if (p >= 4) { openLevel += meanAbs(out, 0, harness.fpp()); }
		}
		openLevel /= 4.0;

		// Phase B: kick on every period - the key drives the bus compressor.
		double duckedLevel = 0.0;
		for (int p = 0; p < 8; ++p)
		{
			feedDc(harness, 1, kick);
			feedDc(harness, 2, bass);
			feedDc(harness, 3, pad);
			const std::vector<SampleFrame> out = harness.render();
			if (p >= 4) { duckedLevel += meanAbs(out, 0, harness.fpp()); }
		}
		duckedLevel /= 4.0;

		const double ratio = duckedLevel / openLevel;

		QVERIFY2(nearValue(static_cast<float>(openLevel), program, 1.0e-5f),
			qPrintable(QString("bus is not transparent without a key: %1 != %2")
				.arg(openLevel).arg(program)));
		QVERIFY2(duckedLevel < 0.5 * openLevel,
			qPrintable(QString("bus did not duck: open %1 ducked %2")
				.arg(openLevel).arg(duckedLevel)));

		// The saved demo project must contain the bus and the sidechain send
		// and no Peak Controller anywhere.
		QDomDocument doc;
		QDomElement root = doc.createElement("root");
		mixer->saveSettings(doc, root);
		doc.appendChild(root);
		const QString xml = doc.toString();
		QVERIFY2(xml.contains("<bus"), "saved demo project has no <bus> element");
		QVERIFY2(xml.contains("<sidechain-send"),
			"saved demo project has no <sidechain-send> element");
		QVERIFY2(xml.contains("name=\"compressor\""),
			"saved demo project does not contain the compressor");
		QVERIFY2(!xml.contains("peakcontroller", Qt::CaseInsensitive),
			"saved demo project contains a Peak Controller");
		QCOMPARE(xml.count("<effect "), 1);

		evidence("DEMO_BUS bus=%d bass=%.4f pad=%.4f kick=%.4f program=%.4f "
			"open=%.6f ducked=%.6f ratio=%.4f drop_db=%.2f effect=%s "
			"peakcontroller_present=%d effects_in_project=%d",
			bus, bass, pad, kick, program, openLevel, duckedLevel, ratio,
			toDb(ratio), effectName.toUtf8().constData(),
			xml.contains("peakcontroller", Qt::CaseInsensitive) ? 1 : 0,
			static_cast<int>(xml.count("<effect ")));
	}

	//! Tilt must bias the detector even when the detector reads an external
	//! sidechain: Tilt is documented as biasing the sidechain toward the low
	//! or high frequencies, so with a sidechain keyed by a steady DC signal
	//! the Tilt setting must change how hard the bus is ducked. Before the fix
	//! the Tilt filter ran on the channel signal only, so the external key was
	//! never tilted and both settings ducked identically.
	void tiltAlsoBiasesAnExternalSidechainKey()
	{
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		const int bus = mixer->createBusChannel();
		mixer->channelSendModel(1, 0)->setValue(0.0f); // key channel is not audible
		QVERIFY(mixer->createChannelSend(2, bus, 1.0f) != nullptr);
		QVERIFY(mixer->createSidechainSend(1, bus, 1.0f,
			SidechainTapPoint::PostFader) != nullptr);

		EffectChain* busChain = chainOf(mixer, bus);
		Effect* compressor = Effect::instantiate("compressor", busChain, nullptr);
		QVERIFY2(compressor != nullptr,
			"native Compressor plugin could not be instantiated");
		busChain->appendEffect(compressor);

		PeriodHarness harness(mixer);
		const float key = 0.5f;
		const float program = 0.02f;

		//! Configure the compressor through its normal XML path and measure the
		//! steady level the bus is ducked to with that Tilt setting.
		auto duckedLevelForTilt = [&](const char* tilt) {
			QDomDocument doc;
			QDomElement effect = doc.createElement("effect");
			effect.setAttribute("on", "1");
			effect.setAttribute("wet", "1");
			QDomElement controls = doc.createElement("CompressorControls");
			controls.setAttribute("threshold", "-20");
			controls.setAttribute("ratio", "20");
			controls.setAttribute("attack", "1");
			controls.setAttribute("release", "50");
			controls.setAttribute("knee", "0");
			controls.setAttribute("peakmode", "1");
			controls.setAttribute("rms", "1");
			controls.setAttribute("autoMakeup", "0");
			controls.setAttribute("outGain", "0");
			controls.setAttribute("tilt", tilt);
			effect.appendChild(controls);
			compressor->restoreState(effect);

			double level = 0.0;
			int measured = 0;
			for (int p = 0; p < 16; ++p)
			{
				feedDc(harness, 1, key);
				feedDc(harness, 2, program);
				const std::vector<SampleFrame> out = harness.render();
				// Skip the first half: the tilt filter and the envelope settle.
				if (p >= 8) { level += meanAbs(out, 0, harness.fpp()); ++measured; }
			}
			return level / measured;
		};

		const double flat = duckedLevelForTilt("0");
		const double lowBiased = duckedLevelForTilt("-6");

		QVERIFY2(flat > 0.0, "the bus measured silence with the key on");
		QVERIFY2(lowBiased < flat,
			qPrintable(QString("Tilt did not bias the external sidechain key: "
				"flat %1, low-biased %2").arg(flat).arg(lowBiased)));

		evidence("SIDECHAIN_TILT key=%.4f program=%.4f flat=%.6f low_biased=%.6f "
			"drop_db=%.2f", key, program, flat, lowBiased, toDb(lowBiased / flat));
	}

	//! A sidechain send that would close a scheduling cycle is refused.
	void cycleFormingSidechainSendIsRejected()
	{
		auto mixer = Engine::mixer();
		mixer->clear(); // each test builds its own graph from the master channel
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		MixerSidechainRoute* forward = mixer->createSidechainSend(1, 2, 1.0f);
		QVERIFY(forward != nullptr);
		MixerSidechainRoute* backward = mixer->createSidechainSend(2, 1, 1.0f);
		QVERIFY2(backward == nullptr, "cycle-forming sidechain send was accepted");
		QVERIFY2(mixer->channelSidechainSend(2, 1) == nullptr,
			"a cycle-forming sidechain route was left in the graph");

		evidence("CYCLE_GUARD forward_created=%d backward_created=%d route_left=%d",
			forward != nullptr ? 1 : 0, backward != nullptr ? 1 : 0,
			mixer->channelSidechainSend(2, 1) == nullptr ? 0 : 1);
	}

	//! Q050-161: worker reads of a prepared ramp are cache hits that take no
	//! lock, while control updates made during the period wait for the period
	//! boundary and the next serial prepass recomputes from them. Four periods:
	//! (1) ramp A is read from a realtime worker while another thread holds the
	//! legacy value-buffer mutex AND a control thread is blocked trying to write
	//! two values - every read is a hit with ramp A's exact bits; (2) the
	//! writes land at the boundary and the prepass interpolates old -> new
	//! exactly as the legacy algorithm; (3) a newly published ramp B replaces
	//! it; (4) without a ramp and without a new write the buffer is null and
	//! the static value is the last write.
	void cachedRampHitsTakeNoLockAndRecomputeAfterConcurrentUpdates()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 2) { mixer->createChannel(); }
		AudioEngine* const engine = Engine::audioEngine();
		FloatModel* const gain = &mixer->mixerChannel(1)->m_volumeModel;
		gain->setValue(0.5f);
		PeriodHarness harness(mixer);
		const f_cnt_t fpp = harness.fpp();

		AutomationRamp rampA;
		QVERIFY(rampA.addKnot(0, 0.125f));
		QVERIFY(rampA.addKnot(fpp - 1, 0.875f));
		AutomationRamp rampB;
		QVERIFY(rampB.addKnot(0, 1.5f));
		QVERIFY(rampB.addKnot(fpp - 1, 0.25f));

		constexpr int Reads = 256;
		std::vector<float> preparedA;
		float writtenFirst = 0.0f;
		float writtenSecond = 0.0f;
		{
			// Period 1: this thread is the render owner (it holds the change lock).
			std::optional<AudioEngine::RequestChangesGuard> period{engine->requestChangesGuard()};
			gain->publishAutomationRamp(rampA);
			engine->prepareAutomatableModelBuffers();
			preparedA = readBufferOnRealtimeWorker(gain, 1);
			QCOMPARE(preparedA.size(), static_cast<std::size_t>(fpp));
			QVERIFY(std::fabs(preparedA.front() - 0.125f) < 1.0e-3f);
			QVERIFY(std::fabs(preparedA.back() - 0.875f) < 1.0e-3f);

			// A control write during the period waits for the boundary; it never
			// makes the audio side wait.
			std::atomic<bool> written{false};
			std::thread control([&]
			{
				gain->setValue(0.25f);
				writtenFirst = gain->value();
				gain->setValue(0.75f);
				writtenSecond = gain->value();
				written.store(true, std::memory_order_release);
			});
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			while (engine->modelChangeWaiters() == 0 && std::chrono::steady_clock::now() < deadline)
			{
				std::this_thread::yield();
			}
			const bool writerWaiting = engine->modelChangeWaiters() > 0;

			QMutex& sentinel = static_cast<AutomatableModel*>(gain)->m_valueBufferMutex;
			std::promise<void> holding;
			std::promise<void> release;
			std::shared_future<void> released = release.get_future().share();
			std::thread holder([&sentinel, &holding, released]
			{
				const QMutexLocker held(&sentinel);
				holding.set_value();
				released.wait();
			});
			holding.get_future().wait();

			s_cacheHits.store(0);
			s_cacheHitOffRealtime.store(0);
			AutomatableModel::setValueBufferCacheHitProbeForTest(&PhaseDSidechainTest::countCacheHit);
			std::promise<std::vector<float>> readDone;
			auto readResult = readDone.get_future();
			std::thread reader([gain, &readDone, fpp]
			{
				const RealtimeScope realtime;
				std::vector<float> mismatch;
				const ValueBuffer* first = nullptr;
				for (int read = 0; read < Reads; ++read)
				{
					const ValueBuffer* buffer = gain->valueBuffer();
					if (buffer == nullptr || static_cast<f_cnt_t>(buffer->length()) != fpp
						|| (first != nullptr && buffer != first))
					{
						mismatch.push_back(static_cast<float>(read));
						continue;
					}
					first = buffer;
				}
				std::vector<float> lastRead;
				if (first != nullptr) { lastRead.assign(first->values(), first->values() + fpp); }
				if (!mismatch.empty()) { lastRead.clear(); }
				readDone.set_value(lastRead);
			});
			const bool completed = readResult.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
			release.set_value();
			holder.join();
			reader.join();
			AutomatableModel::setValueBufferCacheHitProbeForTest(nullptr);
			const bool writtenInsidePeriod = written.load(std::memory_order_acquire);
			const std::vector<float> hitValues = readResult.get();

			Controller::triggerFrameCounter();
			AutomatableModel::incrementPeriodCounter();
			// Releasing the change lock is the period boundary; every thread is joined before any check, so a
			// failing check reports instead of leaving a thread behind.
			period.reset();
			control.join();

			QVERIFY2(writerWaiting, "the control writer never reached the change lock");
			QVERIFY2(completed, "a cache-hit valueBuffer() read waited on a lock (Q050-161)");
			QCOMPARE(s_cacheHits.load(), Reads);
			QCOMPARE(s_cacheHitOffRealtime.load(), 0);
			QCOMPARE(hitValues.size(), preparedA.size());
			for (f_cnt_t frame = 0; frame < fpp; ++frame)
			{
				QCOMPARE(std::bit_cast<std::uint32_t>(hitValues[frame]),
					std::bit_cast<std::uint32_t>(preparedA[frame]));
			}
			QVERIFY2(!writtenInsidePeriod, "the control write landed inside the render period");
			QVERIFY(written.load(std::memory_order_acquire));
		}

		// Period 2: the prepass recomputes from the published pair.
		const std::vector<float> interpolated = preparePeriodAndRead(gain, nullptr);
		ValueBuffer legacy(fpp);
		legacy.interpolate(writtenFirst, writtenSecond);
		QCOMPARE(interpolated.size(), static_cast<std::size_t>(fpp));
		for (f_cnt_t frame = 0; frame < fpp; ++frame)
		{
			QCOMPARE(std::bit_cast<std::uint32_t>(interpolated[frame]),
				std::bit_cast<std::uint32_t>(legacy.values()[frame]));
		}

		// Period 3: a new ramp replaces the cache in the next prepass.
		const std::vector<float> preparedB = preparePeriodAndRead(gain, &rampB);
		QCOMPARE(preparedB.size(), static_cast<std::size_t>(fpp));
		QVERIFY(std::fabs(preparedB.front() - 1.5f) < 1.0e-3f);
		QVERIFY(std::fabs(preparedB.back() - 0.25f) < 1.0e-3f);

		// Period 4: nothing sample-exact; the static value is the last write.
		QVERIFY(preparePeriodAndRead(gain, nullptr).empty());
		QCOMPARE(gain->value(), writtenSecond);

		evidence("Q050_161_CONCURRENT_RAMP reads=%d hits=%d waited=0 first_write=%.4f second_write=%.4f",
			Reads, s_cacheHits.load(), static_cast<double>(writtenFirst), static_cast<double>(writtenSecond));
	}

	//! Q050-161: the full-mixer render of a sample-accurate ramp, with the
	//! fader's cache-hit reads instrumented on the rendering thread, completes
	//! while the legacy mutex is held, allocates nothing, answers the fader from
	//! the cache, and is bit-identical to the reference render pinned by
	//! AutomationPrepassProofTest (source=ramp).
	void instrumentedRampRenderHitsCacheWithoutLockAndMatchesReference()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }
		FloatModel* const gain = &mixer->mixerChannel(1)->m_volumeModel;
		gain->setValue(0.75f);
		PeriodHarness harness(mixer);
		AutomationRamp ramp;
		QVERIFY(ramp.addKnot(0, 0.125f));
		QVERIFY(ramp.addKnot(harness.fpp() - 1, 0.875f));
		gain->publishAutomationRamp(ramp);
		feedDc(harness, 1, 0.25f);

		s_cacheHits.store(0);
		s_cacheHitOffRealtime.store(0);
		AutomatableModel::setValueBufferCacheHitProbeForTest(&PhaseDSidechainTest::countCacheHit);
		std::uint64_t allocations = 0;
		const bool completed = renderCompletesWhileCacheMutexHeld(gain, harness, &allocations);
		AutomatableModel::setValueBufferCacheHitProbeForTest(nullptr);
		QVERIFY2(completed, "the ramp render waited on m_valueBufferMutex (Q050-161)");
		QCOMPARE(allocations, std::uint64_t{0});
		QVERIFY2(s_cacheHits.load() > 0, "the fader's valueBuffer() was not answered from the period cache");
		QCOMPARE(s_cacheHitOffRealtime.load(), 0);
		const QByteArray rendered = sha256(m_lastRender);
		QCOMPARE(rendered,
			QByteArrayLiteral("a7348883c00f4f81640c7f0f022a02d4ed706e60312431da5fcf5024d18c5a69"));
		evidence("Q050_161_INSTRUMENTED_RENDER hits=%d allocations=%llu sha256=%s", s_cacheHits.load(),
			static_cast<unsigned long long>(allocations), rendered.constData());
	}

	//! Soloing a channel must keep its sidechain sources processing, so the
	//! soloed channel's detector still hears them, while they stay inaudible.
	void soloKeepsASidechainSourceFeedingTheDetector()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		auto* probe = new TapProbeEffect(chainOf(mixer, 2));
		chainOf(mixer, 2)->appendEffect(probe);
		QVERIFY(mixer->createSidechainSend(1, 2, 1.0f, SidechainTapPoint::PreFader) != nullptr);

		PeriodHarness harness(mixer);
		const double baselineB = renderFed(harness, {{2, 0.1f}});
		const double baselineAB = renderFed(harness, {{1, 0.5f}, {2, 0.1f}});
		evidence("SOLO_SC_A baselineB=%.6f baselineAB=%.6f", baselineB, baselineAB);
		QVERIFY2(baselineAB > baselineB + 0.3, "the baseline does not separate A from B");

		probe->reset();
		mixer->mixerChannel(2)->m_soloModel.setValue(true);
		const double soloed = renderFed(harness, {{1, 0.5f}, {2, 0.1f}});
		const bool sawSidechain = probe->sawSidechain();
		const float key = probe->firstL();
		const bool aMuted = mixer->mixerChannel(1)->m_muteModel.value();
		evidence("SOLO_SC_A soloMaster=%.6f probeSaw=%d probeFirstL=%.6f aMuteModel=%d",
			soloed, sawSidechain ? 1 : 0, key, aMuted ? 1 : 0);

		mixer->mixerChannel(2)->m_soloModel.setValue(false);
		const double restored = renderFed(harness, {{1, 0.5f}, {2, 0.1f}});
		const bool aMutedAfter = mixer->mixerChannel(1)->m_muteModel.value();
		evidence("SOLO_SC_A restoredMaster=%.6f aMuteModelAfter=%d", restored, aMutedAfter ? 1 : 0);

		QVERIFY2(sawSidechain, "the soloed channel's detector saw no sidechain");
		QVERIFY2(nearValue(key, 0.5f), qPrintable(QString("detector signal %1 != 0.5: the "
			"muted sidechain source did not process under solo").arg(key)));
		QVERIFY2(aMuted, "the sidechain source's mute model must stay set under solo");
		QVERIFY2(std::fabs(soloed - baselineB) < 1.0e-4, qPrintable(QString("solo master "
			"%1 != B-only baseline %2: the sidechain source is audible").arg(soloed).arg(baselineB)));
		QVERIFY2(std::fabs(restored - baselineAB) < 1.0e-4, qPrintable(QString("unsolo master "
			"%1 != A+B baseline %2").arg(restored).arg(baselineAB)));
		QVERIFY2(!aMutedAfter, "unsolo must restore the source's mute model");
	}

	//! The upstream of a sidechain source (here a regular send into it) keeps
	//! processing as well, otherwise the source itself has nothing to key on.
	void soloKeepsTheUpstreamOfASidechainSourceProcessing()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 4) { mixer->createChannel(); }

		auto* probe = new TapProbeEffect(chainOf(mixer, 2));
		chainOf(mixer, 2)->appendEffect(probe);
		QVERIFY(mixer->createChannelSend(3, 1, 1.0f) != nullptr);
		QVERIFY(mixer->createSidechainSend(1, 2, 1.0f, SidechainTapPoint::PreFader) != nullptr);

		PeriodHarness harness(mixer);
		const double baselineB = renderFed(harness, {{2, 0.1f}});
		const double baselineXB = renderFed(harness, {{3, 0.5f}, {2, 0.1f}});
		evidence("SOLO_SC_B baselineB=%.6f baselineXB=%.6f", baselineB, baselineXB);
		QVERIFY2(baselineXB > baselineB + 0.3, "the baseline does not separate X from B");

		probe->reset();
		mixer->mixerChannel(2)->m_soloModel.setValue(true);
		const double soloed = renderFed(harness, {{3, 0.5f}, {2, 0.1f}});
		const bool sawSidechain = probe->sawSidechain();
		const float key = probe->firstL();
		const bool xMuted = mixer->mixerChannel(3)->m_muteModel.value();
		const bool aMuted = mixer->mixerChannel(1)->m_muteModel.value();
		evidence("SOLO_SC_B soloMaster=%.6f probeSaw=%d probeFirstL=%.6f xMute=%d aMute=%d",
			soloed, sawSidechain ? 1 : 0, key, xMuted ? 1 : 0, aMuted ? 1 : 0);

		mixer->mixerChannel(2)->m_soloModel.setValue(false);

		QVERIFY2(sawSidechain, "the soloed channel's detector saw no sidechain");
		QVERIFY2(nearValue(key, 0.5f), qPrintable(QString("detector signal %1 != 0.5: the "
			"upstream of the sidechain source did not process under solo").arg(key)));
		QVERIFY2(xMuted && aMuted, "the upstream and the source must stay muted in the UI");
		QVERIFY2(std::fabs(soloed - baselineB) < 1.0e-4, qPrintable(QString("solo master "
			"%1 != B-only baseline %2: X or A is audible").arg(soloed).arg(baselineB)));
	}

	//! A source the user muted before the solo stays silent: unchanged behaviour.
	void aUserMutedSidechainSourceStaysSilentUnderSolo()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		auto* probe = new TapProbeEffect(chainOf(mixer, 2));
		chainOf(mixer, 2)->appendEffect(probe);
		QVERIFY(mixer->createSidechainSend(1, 2, 1.0f, SidechainTapPoint::PreFader) != nullptr);

		PeriodHarness harness(mixer);
		const double baselineB = renderFed(harness, {{2, 0.1f}});

		mixer->mixerChannel(1)->m_muteModel.setValue(true);
		probe->reset();
		mixer->mixerChannel(2)->m_soloModel.setValue(true);
		const double soloed = renderFed(harness, {{1, 0.5f}, {2, 0.1f}});
		const float key = probe->firstL();
		evidence("SOLO_SC_C baselineB=%.6f soloMaster=%.6f probeFirstL=%.6f", baselineB, soloed, key);

		mixer->mixerChannel(2)->m_soloModel.setValue(false);
		mixer->mixerChannel(1)->m_muteModel.setValue(false);

		QVERIFY2(nearValue(key, 0.0f), qPrintable(QString("detector signal %1 != 0: a source "
			"the user muted must stay silent under solo").arg(key)));
		QVERIFY2(std::fabs(soloed - baselineB) < 1.0e-4, qPrintable(QString("solo master "
			"%1 != B-only baseline %2").arg(soloed).arg(baselineB)));
	}

private:
	static std::atomic<int> s_cacheHits;
	static std::atomic<int> s_cacheHitOffRealtime;
	static void countCacheHit(AutomatableModel*)
	{
		s_cacheHits.fetch_add(1, std::memory_order_relaxed);
		if (!RealtimeScope::isActive()) { s_cacheHitOffRealtime.fetch_add(1, std::memory_order_relaxed); }
	}

	//! Reads @a model's period buffer once from a realtime worker thread (the
	//! shape of a mixer job); an empty vector means the read returned null.
	static std::vector<float> readBufferOnRealtimeWorker(AutomatableModel* model, int reads)
	{
		std::vector<float> values;
		std::thread worker([model, reads, &values]
		{
			const RealtimeScope realtime;
			const ValueBuffer* buffer = nullptr;
			for (int read = 0; read < reads; ++read) { buffer = model->valueBuffer(); }
			if (buffer != nullptr) { values.assign(buffer->values(), buffer->values() + buffer->length()); }
		});
		worker.join();
		return values;
	}

	//! One serial period: publish @a ramp (if any), run the prepass, read from a
	//! realtime worker, close the period.
	static std::vector<float> preparePeriodAndRead(AutomatableModel* model, const AutomationRamp* ramp)
	{
		auto period = Engine::audioEngine()->requestChangesGuard();
		if (ramp != nullptr) { model->publishAutomationRamp(*ramp); }
		Engine::audioEngine()->prepareAutomatableModelBuffers();
		std::vector<float> values = readBufferOnRealtimeWorker(model, 2);
		Controller::triggerFrameCounter();
		AutomatableModel::incrementPeriodCounter();
		return values;
	}

	bool renderCompletesWhileCacheMutexHeld(AutomatableModel* model, PeriodHarness& harness,
		std::uint64_t* allocations)
	{
		QMutex& mutex = model->m_valueBufferMutex;
		std::promise<void> holding;
		std::promise<void> release;
		std::shared_future<void> released = release.get_future().share();
		std::thread holder([&mutex, &holding, released]
		{
			const QMutexLocker held(&mutex);
			holding.set_value();
			released.wait();
		});
		holding.get_future().wait();

		std::promise<void> rendered;
		std::future<void> done = rendered.get_future();
		std::thread renderThread([this, &harness, allocations, &rendered]
		{
			test::resetAllocationCount();
			const bool wasCounting = test::tlCountAllocations;
			test::tlCountAllocations = true;
			const std::vector<SampleFrame>& out = harness.render();
			test::tlCountAllocations = wasCounting;
			m_lastRender = out;
			*allocations = test::tlAllocationCount;
			rendered.set_value();
		});
		const bool completed = done.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
		release.set_value();
		holder.join();
		renderThread.join();
		return completed;
	}

	std::unique_ptr<QTemporaryDir> m_pluginDir;
	std::vector<SampleFrame> m_lastRender;
};

std::atomic<int> PhaseDSidechainTest::s_cacheHits{0};
std::atomic<int> PhaseDSidechainTest::s_cacheHitOffRealtime{0};

QTEST_GUILESS_MAIN(PhaseDSidechainTest)
#include "PhaseDSidechainTest.moc"
