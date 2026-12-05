/*
 * Vst3EffectIntegrationTest.cpp - headless end-to-end test of the VST3 effect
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

#include <QtTest>

#include <QDataStream>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

#include "AudioBus.h"
#include "BufferManager.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Plugin.h"
#include "Song.h"
#include "Vst3Effect.h"
#include "Vst3EffectControls.h"
#include "plugin_export.h" // PLUGIN_EXPORT of the vst3effect plug-in

#include "Vst3ChunkProbeState.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#ifndef VST3_TEST_PLUGIN_PATH
#define VST3_TEST_PLUGIN_PATH ""
#endif

//! The in-tree witness fixture (tests/data/vst3-chunk-probe), the subject of the
//! transport-position case: the SDK's sample effect cannot report what the host told it.
#ifndef VST3_CHUNK_PROBE_PATH
#define VST3_CHUNK_PROBE_PATH ""
#endif

namespace lmms
{

class Vst3EffectIntegrationTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();
	void testProcessesAudioThroughAudioBus();
	void testASidechainChannelIsNotMixedIntoTheSecondOutput();
	void testWrapperProcessingIsQuiescedDuringReprepare();
	void testStateRoundTripThroughMmp();
	void testParameterFallbackWithoutStateChunks();
	void testAValueTheChunksDoNotCarryIsRestoredFromTheHost();
	void testLatencyChangeFromThePlugInThreadIsDeferredToTheControlThread();
	void testRendersBeforeAfterWav();

	// Cluster 5458: the transport a transport-synced plug-in reads is the project's,
	// not a host-local counter (the subject is the in-tree chunk-probe fixture).
	void testTheFirstBlockReportsTheProjectPosition();
	void testEachBlockOfPlaybackReportsItsStartPosition();
	void testATempoChangeIsIntegralToTheProjectPosition();
	void testALoopWrapMovesThePositionBackAndLeavesContinuousInvalid();

private:
	auto makeKey() const -> Plugin::Descriptor::SubPluginFeatures::Key;
	auto makeProbeKey() const -> Plugin::Descriptor::SubPluginFeatures::Key;
};

namespace
{

//! The fixture's state mirror (tests/src/plugins/Vst3ChunkProbeState.h).
namespace chunkprobe = vst3::chunkprobe;

constexpr double kPi = 3.14159265358979323846;

auto rms(const std::vector<float>& samples) -> double
{
	double sum = 0.0;
	for (const auto sample : samples)
	{
		sum += static_cast<double>(sample) * static_cast<double>(sample);
	}
	return std::sqrt(sum / static_cast<double>(samples.size()));
}

/*! The project position, in frames, that a block starting at @a tick must be told: the elapsed
 *  time of every tempo segment before the tick, converted to frames at the engine's rate, plus the
 *  frame the tick is part-way through. @a map is the test's OWN map (empty for "no map in force"),
 *  so a case compares the plug-in's report against the timeline the test authored - not against the
 *  accessor or the function the product calls. With an empty map framesAtTick() is the engine's own
 *  scalar expression, which is what an inactive map means (include/TempoMap.h).
 */
auto projectFrameAt(const TempoMap& map, tick_t tick) -> std::int64_t
{
	Song* const song = Engine::getSong();
	const auto& timeline = song->getTimeline(Song::PlayMode::Song);
	const sample_rate_t rate = Engine::audioEngine()->outputSampleRate();
	return static_cast<std::int64_t>(
		map.framesAtTick(tick, rate, static_cast<int>(song->getTempo()))
		+ static_cast<double>(timeline.frameOffset()));
}

/*! The position the block that starts NOW must be told, from the authored @a map. */
auto currentBlockFrame(const TempoMap& map) -> std::int64_t
{
	return projectFrameAt(map, Engine::getSong()->getPlayPos(Song::PlayMode::Song).getTicks());
}

/*! Seeks the project's timeline (not the song's current mode) to @a ticks. */
void seekProjectTo(tick_t ticks)
{
	Engine::getSong()->setPlayPos(ticks, Song::PlayMode::Song);
}

/*! One engine period: STAGE 0 captures where the block starts and advances the song for it, then the
 *  stages run. The device is stopped in this fixture (initTestCase), so this call is the only thing
 *  that renders - the same call AudioDummy paces (src/core/audio/AudioDummy.cpp). */
void renderOnePeriod()
{
	Engine::audioEngine()->renderNextPeriod();
}

/*! Publishes @a map to the song and returns the copy the expectations are computed from. */
auto authorTempoMap(const TempoMap& map) -> TempoMap
{
	Engine::getSong()->tempoMap().edit([&map](TempoMap& target) {
		target = map;
		return true;
	});
	return map;
}

/*! The fixture's own account of the blocks it was given, read from the plug-in's saved state. */
auto readProbeState(Vst3Effect* effect, chunkprobe::ProbeState* state) -> bool
{
	QByteArray component;
	QByteArray controller;
	if (effect == nullptr || effect->plugin() == nullptr
		|| !effect->plugin()->saveState(&component, &controller))
	{
		return false;
	}
	if (component.size() != static_cast<int>(sizeof(*state))) { return false; }
	std::memcpy(state, component.constData(), sizeof(*state));
	return state->magic == chunkprobe::ProbeStateMagic
		&& state->version == chunkprobe::ProbeStateVersion;
}

/*! Renders one request of @a frames frames through @a chain and hands back the fixture's account
 *  of the call it was given last. */
auto driveOneRequest(EffectChain& chain, Vst3Effect* effect, int frames, chunkprobe::ProbeState* state) -> bool
{
	std::vector<SampleFrame> storage(static_cast<std::size_t>(frames), SampleFrame{});
	SampleFrame* busData[1] = {storage.data()};
	AudioBus bus{busData, 1, static_cast<f_cnt_t>(frames)};
	if (!chain.processAudioBuffer(bus)) { return false; }
	return readProbeState(effect, state);
}

//! The fixture's state flags, as the VST3 ProcessContext spells them.
auto stateHas(const chunkprobe::ProbeState& state, Steinberg::Vst::ProcessContext::StatesAndFlags flag) -> bool
{
	return (state.contextStateLast & static_cast<std::int32_t>(flag)) != 0;
}

//! Where a rendered WAV for inspection goes, on THIS platform.
//!
//! The two write sites used to spell "/tmp/vst3_before.wav" literally, which is
//! a POSIX assumption rather than a path: on Windows "/tmp" resolves to
//! "C:/tmp", that directory does not exist, QFile::open() fails and the
//! QVERIFY at the write site fails on a box whose hosting is otherwise fine.
//! That is exactly what reddened msvc-x64 (job 103762607470,
//! Vst3EffectIntegrationTest.cpp(293)) while the same test passed on Linux and
//! macOS, where "/tmp" does exist. QDir::tempPath() is the platform's own
//! temporary directory ($TMPDIR, %TMP%/%TEMP%, /tmp), and the resolved path is
//! logged so the artefact can be found afterwards.
auto renderedWavPath(const QString& name) -> QString
{
	const auto path = QDir{QDir::tempPath()}.filePath(name);
	qInfo("rendered wav: %s", qPrintable(path));
	return path;
}

//! Minimal 16-bit stereo PCM WAV writer, so rendered audio can be inspected.
auto writeWav(const QString& path, const std::vector<float>& samples, int sampleRate) -> bool
{
	QFile file{path};
	if (!file.open(QIODevice::WriteOnly)) { return false; }

	QDataStream out{&file};
	out.setByteOrder(QDataStream::LittleEndian);

	const auto dataBytes = static_cast<quint32>(samples.size() * 2 * sizeof(qint16));
	out.writeRawData("RIFF", 4);
	out << quint32(36 + dataBytes);
	out.writeRawData("WAVE", 4);
	out.writeRawData("fmt ", 4);
	out << quint32(16) << quint16(1) << quint16(2) << quint32(sampleRate)
	    << quint32(sampleRate * 2 * sizeof(qint16)) << quint16(2 * sizeof(qint16))
	    << quint16(16);
	out.writeRawData("data", 4);
	out << dataBytes;

	for (const auto sample : samples)
	{
		const auto pcm = static_cast<qint16>(
			std::clamp(sample, -1.0f, 1.0f) * 32767.0f);
		out << pcm << pcm;
	}

	return file.error() == QFileDevice::NoError;
}

} // namespace

extern "C" Plugin::Descriptor PLUGIN_EXPORT vst3effect_plugin_descriptor;

auto Vst3EffectIntegrationTest::makeKey() const -> Plugin::Descriptor::SubPluginFeatures::Key
{
	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.desc = &vst3effect_plugin_descriptor;
	key.name = QStringLiteral("AGain Sample Accurate");
	key.attributes["file"] = QStringLiteral(VST3_TEST_PLUGIN_PATH);
	key.attributes["class"] = QStringLiteral("AGain Sample Accurate");
	return key;
}

auto Vst3EffectIntegrationTest::makeProbeKey() const -> Plugin::Descriptor::SubPluginFeatures::Key
{
	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.desc = &vst3effect_plugin_descriptor;
	key.name = QStringLiteral("Zene VST3 Chunk Probe");
	key.attributes["file"] = QStringLiteral(VST3_CHUNK_PROBE_PATH);
	key.attributes["class"] = QStringLiteral("Zene VST3 Chunk Probe");
	return key;
}

void Vst3EffectIntegrationTest::initTestCase()
{
	Engine::init(true);
	Engine::audioEngine()->audioDev()->stopProcessing();
	if (!QFileInfo::exists(QStringLiteral(VST3_TEST_PLUGIN_PATH)))
	{
		QSKIP("no VST3 test plug-in available (build the SDK's 'again' sample)");
	}
}

void Vst3EffectIntegrationTest::cleanupTestCase()
{
	Engine::destroy();
}

void Vst3EffectIntegrationTest::testProcessesAudioThroughAudioBus()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());

	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	QVERIFY(controls->paramModels().size() >= 2);

	// id 1 is "Gain"; id 0 is the stepped bypass switch
	auto* gain = controls->modelForParam(1);
	QVERIFY(gain != nullptr);
	gain->setValue(0.5f);

	SampleFrame storage[fpp];
	for (f_cnt_t f = 0; f < fpp; ++f)
	{
		storage[f][0] = 0.5f;
		storage[f][1] = -0.25f;
	}
	SampleFrame* busData[1] = { storage };
	AudioBus bus{busData, 1, fpp};

	QVERIFY(chain.processAudioBuffer(bus));

	for (f_cnt_t f = 0; f < fpp; ++f)
	{
		QVERIFY2(std::abs(storage[f][0] - 0.25f) < 1e-6f,
			qPrintable(QStringLiteral("left %1").arg(storage[f][0])));
		QVERIFY2(std::abs(storage[f][1] + 0.125f) < 1e-6f,
			qPrintable(QStringLiteral("right %1").arg(storage[f][1])));
	}
	qInfo("effect chain: input 0.5/-0.25, gain 0.5 -> measured out[0]=%.9f out[1]=%.9f",
		storage[0][0], storage[0][1]);
}

/*! Cluster new-p8-263: the layout the finding reports, driven through the hosted VST3 path - a mono main
 *  input bus, a side-chain bus starting at flattened channel 1, and two outputs. The two input channels
 *  carry different samples and the mix is half dry, so the second output's value says whether the key
 *  channel reached the dry side of the mix. Channel 1 is past the main input bus, so the mix must leave it
 *  fully wet: the plug-in's own output and nothing else. A dry contribution from channel 1 would show up as
 *  0.5 * key + 0.5 * wet, which the assertion below separates by 0.0625.
 *
 *  The SDK's test effect ("AGain Sample Accurate") declares one stereo port pair and no auxiliary input,
 *  so the layout is reported through Vst3Effect::setBusLayoutForTest(); the plug-in call, the key remap in
 *  processImpl() and the wet/dry mix are the effect's own code. */
void Vst3EffectIntegrationTest::testASidechainChannelIsNotMixedIntoTheSecondOutput()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());

	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(1); // id 1 is "Gain": the plug-in's output is gain * input
	QVERIFY(gain != nullptr);
	gain->setValue(0.5f);

	// A half-dry mix, set through the effect's own saved attribute so both halves of the mix are nonzero.
	QDomDocument settingsDoc;
	auto settings = settingsDoc.createElement(QStringLiteral("effect"));
	effect->saveGenericSettings(settingsDoc, settings);
	settings.setAttribute(QStringLiteral("wet"), QStringLiteral("0.5"));
	effect->loadSettings(settings);
	QVERIFY2(std::abs(effect->wetLevel() - 0.5f) < 1e-6f,
		qPrintable(QStringLiteral("wet level %1").arg(effect->wetLevel())));
	QVERIFY2(std::abs(effect->dryLevel() - 0.5f) < 1e-6f,
		qPrintable(QStringLiteral("dry level %1").arg(effect->dryLevel())));

	// The reported layout: inputs = 1 main channel + 1 key channel, the key bus at flattened channel 1.
	vst3::BusLayout layout;
	layout.inputBusChannels = {1, 1};
	layout.outputBusChannels = {2};
	layout.inputs = 2;
	layout.outputs = 2;
	layout.hasSideChain = true;
	layout.sideChainChannel = 1;
	effect->setBusLayoutForTest(layout);

	constexpr float mainSample = 0.5f;  // channel 0, the main input bus
	constexpr float keySample = -0.25f; // channel 1, the side-chain: never an output's dry source
	SampleFrame storage[fpp];
	for (f_cnt_t f = 0; f < fpp; ++f)
	{
		storage[f][0] = mainSample;
		storage[f][1] = keySample;
	}
	SampleFrame* busData[1] = {storage};
	AudioBus bus{busData, 1, fpp};
	QVERIFY(chain.processAudioBuffer(bus));

	// Known results: the plug-in's output is 0.5 * input on each channel. Output 0 is inside the main bus,
	// so it gets dry * main + wet * 0.5 * main. Output 1 is past the main bus and stays fully wet.
	constexpr float plugInGain = 0.5f;
	const auto wet0 = plugInGain * mainSample;
	const auto wet1 = plugInGain * keySample;
	const auto expected0 = 0.5f * mainSample + 0.5f * wet0; // 0.375
	const auto withKeyAsDry1 = 0.5f * keySample + 0.5f * wet1; // -0.1875, what the bug would give
	for (f_cnt_t f = 0; f < fpp; ++f)
	{
		QVERIFY2(std::abs(storage[f][0] - expected0) < 1e-6f,
			qPrintable(QStringLiteral("frame %1: main output %2, expected %3")
				.arg(f).arg(storage[f][0]).arg(expected0)));
		QVERIFY2(std::abs(storage[f][1] - wet1) < 1e-6f,
			qPrintable(QStringLiteral("frame %1: output 1 is %2, expected the wet value %3 - the "
				"side-chain channel was mixed into it as dry audio (that would give %4)")
				.arg(f).arg(storage[f][1]).arg(wet1).arg(withKeyAsDry1)));
	}
	qInfo("sidechain layout: main %.6f key %.6f, gain %.3f, wet 0.5 dry 0.5 -> out[0]=%.9f out[1]=%.9f "
		"(a key-as-dry mix would give out[1]=%.9f)",
		mainSample, keySample, plugInGain, storage[0][0], storage[0][1], withKeyAsDry1);
}

void Vst3EffectIntegrationTest::testWrapperProcessingIsQuiescedDuringReprepare()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());
	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(1);
	QVERIFY(gain != nullptr);
	gain->setValue(0.5f);

	SampleFrame storage[fpp];
	auto fillInput = [&storage, fpp] {
		for (f_cnt_t frame = 0; frame < fpp; ++frame)
		{
			storage[frame][0] = 0.5f;
			storage[frame][1] = 0.5f;
		}
	};
	fillInput();
	SampleFrame* busData[1] = {storage};
	AudioBus bus{busData, 1, fpp};
	QVERIFY(chain.processAudioBuffer(bus));
	QVERIFY(std::abs(storage[0][0] - 0.25f) < 1e-6f);

	struct PausePoint
	{
		std::atomic<bool> entered{false};
		std::atomic<bool> release{false};
		std::atomic<bool> processed{false};
		bool processSucceeded = false;
		float firstOutput = 0.0f;
	};
	PausePoint pause;
	effect->setReprepareTestHook([](void* context) {
		auto& point = *static_cast<PausePoint*>(context);
		point.entered.store(true, std::memory_order_release);
		while (!point.release.load(std::memory_order_acquire)) { std::this_thread::yield(); }
	}, &pause);

	std::thread audioCall([&] {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while (!pause.entered.load(std::memory_order_acquire)
			&& std::chrono::steady_clock::now() < deadline)
		{
			std::this_thread::yield();
		}
		if (pause.entered.load(std::memory_order_acquire))
		{
			fillInput();
			pause.processSucceeded = chain.processAudioBuffer(bus);
			pause.firstOutput = storage[0][0];
			pause.processed.store(true, std::memory_order_release);
		}
		pause.release.store(true, std::memory_order_release);
	});
	effect->reprepare();
	audioCall.join();

	QVERIFY(pause.entered.load(std::memory_order_acquire));
	QVERIFY(pause.processed.load(std::memory_order_acquire));
	QVERIFY(pause.processSucceeded);
	QVERIFY2(std::abs(pause.firstOutput - 0.5f) < 1e-6f,
		qPrintable(QStringLiteral("wrapper processed plugin audio during re-prepare: %1")
			.arg(pause.firstOutput)));
}

void Vst3EffectIntegrationTest::testStateRoundTripThroughMmp()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);

	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(1);
	QVERIFY(gain != nullptr);

	gain->setValue(0.3f);

	// Deliver the change to the plug-in before saving. Parameter changes reach
	// the processor through processAudioBuffer(), exactly as in a running host.
	SampleFrame storage[fpp];
	auto fillInput = [&storage, fpp] {
		for (f_cnt_t f = 0; f < fpp; ++f)
		{
			storage[f][0] = 0.5f;
			storage[f][1] = 0.5f;
		}
	};
	fillInput();
	SampleFrame* busData[1] = { storage };
	AudioBus bus{busData, 1, fpp};
	QVERIFY(chain.processAudioBuffer(bus));
	QVERIFY2(std::abs(storage[0][0] - 0.15f) < 1e-6f,
		qPrintable(QStringLiteral("delivered %1").arg(storage[0][0])));

	QDomDocument doc;
	QDomElement element = doc.createElement("effect");
	effect->saveSettings(doc, element);
	gain->setValue(0.9f);
	QVERIFY(std::abs(gain->value() - 0.9f) < 1e-6f);

	effect->loadSettings(element);
	QVERIFY2(std::abs(gain->value() - 0.3f) < 1e-6f,
		qPrintable(QStringLiteral("restored %1").arg(gain->value())));

	fillInput();
	QVERIFY(chain.processAudioBuffer(bus));

	QVERIFY2(std::abs(storage[0][0] - 0.15f) < 1e-6f,
		qPrintable(QStringLiteral("processed %1").arg(storage[0][0])));
	qInfo("state round trip: input 0.5, restored gain 0.3 -> measured out[0]=%.9f",
		storage[0][0]);
}

void Vst3EffectIntegrationTest::testParameterFallbackWithoutStateChunks()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(1);
	QVERIFY(gain != nullptr);
	gain->setValue(0.3f);

	SampleFrame storage[fpp];
	auto fillInput = [&storage, fpp] {
		for (f_cnt_t frame = 0; frame < fpp; ++frame)
		{
			storage[frame][0] = 0.5f;
			storage[frame][1] = 0.5f;
		}
	};
	fillInput();
	SampleFrame* busData[1] = {storage};
	AudioBus bus{busData, 1, fpp};
	QVERIFY(chain.processAudioBuffer(bus));
	QVERIFY(std::abs(storage[0][0] - 0.15f) < 1e-6f);

	QDomDocument doc;
	QDomElement element = doc.createElement("effect");
	effect->saveSettings(doc, element);
	auto stateElement = element.firstChildElement(QStringLiteral("vst3"));
	QVERIFY(!stateElement.isNull());
	QVERIFY(!stateElement.firstChildElement(QStringLiteral("parameters")).isNull());
	QVERIFY(!stateElement.firstChildElement(QStringLiteral("componentstate")).isNull());
	stateElement.removeChild(stateElement.firstChildElement(QStringLiteral("componentstate")));
	stateElement.removeChild(stateElement.firstChildElement(QStringLiteral("controllerstate")));

	gain->setValue(0.9f);
	effect->plugin()->notifyController(1, 0.9f);
	effect->loadSettings(element);
	QVERIFY(std::abs(gain->value() - 0.3f) < 1e-6f);

	fillInput();
	QVERIFY(chain.processAudioBuffer(bus));
	QVERIFY2(std::abs(storage[0][0] - 0.15f) < 1e-6f,
		qPrintable(QStringLiteral("restored %1 without state chunks").arg(storage[0][0])));
}

void Vst3EffectIntegrationTest::testRendersBeforeAfterWav()
{
	constexpr f_cnt_t fpp = 48;
	constexpr int sampleRate = 44100;
	// One second of audio, rounded DOWN to a whole number of 48-frame blocks.
	// `totalFrames = sampleRate` is NOT a multiple of fpp (44100 / 48 = 918.75),
	// so the loop below - which writes storage[f] for every f in [0, fpp) and
	// then copies dry[pos + f] out and wet[pos + f] in for the same range - used
	// to run its last iteration 12 frames past the end of both vectors. That is
	// a heap buffer over-run in the TEST, not in the effect: it was found the
	// first time this test was ever built and run (0.2.1 coverage gap 1, the
	// three VST3 effect tests were registered nowhere), where it aborted with
	// "malloc(): corrupted top size". Rounding down keeps the block loop uniform
	// and the assertion (wet RMS = 0.5 * dry RMS) unchanged.
	constexpr int totalFrames = (sampleRate / fpp) * fpp;
	constexpr double frequency = 440.0;
	constexpr float amplitude = 0.5f;

	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());

	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(1);
	QVERIFY(gain != nullptr);
	gain->setValue(0.5f);

	std::vector<float> dry(totalFrames, 0.0f);
	std::vector<float> wet(totalFrames, 0.0f);

	for (int pos = 0; pos < totalFrames; pos += fpp)
	{
		SampleFrame storage[fpp];
		for (f_cnt_t f = 0; f < fpp; ++f)
		{
			const auto sample = amplitude * static_cast<float>(std::sin(
				2.0 * kPi * frequency * static_cast<double>(pos + f) / sampleRate));
			storage[f][0] = sample;
			storage[f][1] = sample;
			dry[static_cast<std::size_t>(pos) + f] = sample;
		}

		SampleFrame* busData[1] = {storage};
		AudioBus bus{busData, 1, fpp};
		QVERIFY(chain.processAudioBuffer(bus));

		for (f_cnt_t f = 0; f < fpp; ++f)
		{
			wet[static_cast<std::size_t>(pos) + f] = storage[f][0];
		}
	}

	QVERIFY(writeWav(renderedWavPath(QStringLiteral("vst3_before.wav")), dry, sampleRate));
	QVERIFY(writeWav(renderedWavPath(QStringLiteral("vst3_after.wav")), wet, sampleRate));

	const auto dryRms = rms(dry);
	const auto wetRms = rms(wet);
	qInfo("wav render: 1 s @ %d Hz, 440 Hz sine amp 0.5, gain 0.5 -> dry RMS=%.9f "
		  "wet RMS=%.9f ratio=%.6f",
		sampleRate, dryRms, wetRms, wetRms / dryRms);
	QVERIFY2(std::abs(wetRms - 0.5 * dryRms) < 1e-4,
		qPrintable(QStringLiteral("dry %1 wet %2").arg(dryRms).arg(wetRms)));
}

/*! stress-4 (b), the effect side of Vst3InstrumentIntegrationTest's case: a SUCCESSFUL chunk load that does not
 *  bring a writable parameter back must not lose it. Gain is set and the effect saved before any block carried it
 *  to the processor - an effect on a silent track is exactly that - so the component state holds the default and
 *  the host's saved <parameters> hold 0.3. Loading it back leaves Gain at 0.3, and the next block applies it. */
void Vst3EffectIntegrationTest::testAValueTheChunksDoNotCarryIsRestoredFromTheHost()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(1);
	QVERIFY(gain != nullptr);
	gain->setValue(0.3f);

	QDomDocument doc;
	QDomElement element = doc.createElement("effect");
	effect->saveSettings(doc, element);
	const auto stateElement = element.firstChildElement(QStringLiteral("vst3"));
	QVERIFY2(!stateElement.firstChildElement(QStringLiteral("componentstate")).isNull(),
		"the effect wrote no state chunk: this case is about a SUCCESSFUL chunk load");

	gain->setValue(0.9f);
	effect->loadSettings(element);
	QVERIFY2(std::abs(gain->value() - 0.3f) < 1e-6f, qPrintable(QStringLiteral("restored %1").arg(gain->value())));

	SampleFrame storage[fpp];
	for (f_cnt_t frame = 0; frame < fpp; ++frame)
	{
		storage[frame][0] = 0.5f;
		storage[frame][1] = 0.5f;
	}
	SampleFrame* busData[1] = {storage};
	AudioBus bus{busData, 1, fpp};
	QVERIFY(chain.processAudioBuffer(bus));
	QVERIFY2(std::abs(storage[0][0] - 0.15f) < 1e-6f, qPrintable(QStringLiteral("processed %1").arg(storage[0][0])));
}

/*! cluster new-p14-363: kLatencyChanged may reach the host on the plug-in's own thread - the audio
 *  thread is one of them - and the callback must not re-align the effect chain there. EffectChain::
 *  refreshLatency() walks the chain and may log (qWarning locks and allocates), which the audio thread
 *  may not do; Vst3Instrument's callback only raises a flag for its poll for the same reason. The
 *  callback raises the flag, and the control thread's poll re-reads the latency and lets the chain
 *  re-align. The fixture has no latency of its own, so the value the plug-in reports is injected
 *  (HostedPlugin::setReportedLatencyForTest) and the report is raised the way the plug-in raises it. */
void Vst3EffectIntegrationTest::testLatencyChangeFromThePlugInThreadIsDeferredToTheControlThread()
{
	constexpr f_cnt_t fpp = 48;
	constexpr std::uint32_t reported = 320;  // frames the plug-in reports after the change
	BufferManager::init(fpp);

	EffectChain chain{nullptr};
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());
	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* plugin = effect->plugin();

	chain.refreshLatency();
	QCOMPARE(effect->latencyFrames(), 0);
	QCOMPARE(chain.latencyFrames(), 0);

	// The plug-in's latency changed, and it says so from its own thread.
	plugin->setReportedLatencyForTest(reported);
	std::thread plugInThread{[plugin] { plugin->raiseLatencyChangedForTest(); }};
	plugInThread.join();

	// Nothing the plug-in thread may not do happened on it: the effect and its chain are where they
	// were. A refresh here would be the chain walk (and its logging) on the audio thread.
	QVERIFY2(effect->latencyFrames() == 0,
		qPrintable(QStringLiteral("the callback read the plug-in's latency on its own thread: %1")
			.arg(effect->latencyFrames())));
	QVERIFY2(chain.latencyFrames() == 0,
		qPrintable(QStringLiteral("the callback re-aligned the chain on its own thread: %1")
			.arg(chain.latencyFrames())));

	// The control thread's poll carries the report through: the cached latency and the chain follow.
	QVERIFY(QMetaObject::invokeMethod(controls, "poll", Qt::DirectConnection));
	QCOMPARE(effect->latencyFrames(), static_cast<int>(reported));
	QCOMPARE(chain.latencyFrames(), static_cast<int>(reported));
}

/*! Cluster 5458, the seek half: an effect built after a seek is told the position the seek left.
 *  The block's start is what the ENGINE captured in STAGE 0 (AudioEngine::periodStartProjectFrame),
 *  so the case drives one real period after the seek - the device is stopped, so this is the only
 *  render - and then the effect, as STAGE 2 does for a channel's chain. */
void Vst3EffectIntegrationTest::testTheFirstBlockReportsTheProjectPosition()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);
	QVERIFY(Engine::getSong() != nullptr);
	Engine::updateFramesPerTick();

	constexpr tick_t seekTick = 3840; // 20 bars of the default 192 ticks per bar
	seekProjectTo(seekTick);
	renderOnePeriod();
	const auto expected = currentBlockFrame(TempoMap{});
	QVERIFY2(expected > 0, "the test's own frame arithmetic produced no position");

	EffectChain chain{nullptr};
	const auto key = makeProbeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());

	chunkprobe::ProbeState state{};
	QVERIFY2(driveOneRequest(chain, effect, fpp, &state),
		"the fixture saved an unexpected state layout");

	QVERIFY2(state.projectTimeFirst != 0,
		"the plug-in was told the host's own frame counter, not the project's position");
	QCOMPARE(state.projectTimeFirst, expected);
	QCOMPARE(state.projectTimeLast, expected);
	// The optional continuous clock is left invalid: this host has one clock, the looping timeline.
	QVERIFY2(!stateHas(state, Steinberg::Vst::ProcessContext::kContTimeValid),
		"the looping project position was advertised as a loop-unwrapped continuous clock");
}

/*! The reported case's playback half: consecutive blocks of a rolling transport. Every block must be
 *  told where IT starts - the position the engine captured before the song advanced for it - so the
 *  numbers a plug-in sees are the block starts, not the block ends (which is what reading the live
 *  timeline after Song::processNextBuffer has advanced it gives). A loop-free map is in force here,
 *  so the expectation is the engine's own scalar expression. */
void Vst3EffectIntegrationTest::testEachBlockOfPlaybackReportsItsStartPosition()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);
	Song* const song = Engine::getSong();
	QVERIFY(song != nullptr);
	Engine::updateFramesPerTick();

	song->stop();
	song->playSong();
	seekProjectTo(96); // bar 1, so the first block is not the top of the song

	EffectChain chain{nullptr};
	const auto key = makeProbeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());

	const TempoMap noMap{};
	std::int64_t previous = -1;
	for (int block = 0; block < 4; ++block)
	{
		// Where this block starts, read BEFORE the period advances the song: that is the position the
		// plug-in must be told, and it is the test's own arithmetic (TempoMap::framesAtTick).
		const auto expected = currentBlockFrame(noMap);
		renderOnePeriod();
		chunkprobe::ProbeState state{};
		QVERIFY2(driveOneRequest(chain, effect, fpp, &state),
			"the fixture saved an unexpected state layout");
		QVERIFY2(state.projectTimeLast == expected,
			qPrintable(QStringLiteral("block %1: the plug-in was told %2, its block starts at %3 "
									  "(the position the block ENDS at is %4)")
					.arg(block)
					.arg(state.projectTimeLast)
					.arg(expected)
					.arg(currentBlockFrame(noMap))));
		QVERIFY2(expected > previous, "the transport did not advance between blocks");
		previous = expected;
	}
	song->stop();
}

/*! A tempo-map change: the project position is elapsed TIME, so the segments before the change keep
 *  their own rate. Multiplying every preceding tick by the rate in force now - what a plain
 *  ticks * framesPerTick does - moves the whole history whenever the tempo changes. The map is the
 *  test's own, and the expectation is its integral, so an implementation that forgets the earlier
 *  segment fails by the whole first segment. Playback runs through the change and the case also
 *  seeks past it, which separates the two answers by more than a block either way. */
void Vst3EffectIntegrationTest::testATempoChangeIsIntegralToTheProjectPosition()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);
	Song* const song = Engine::getSong();
	QVERIFY(song != nullptr);

	constexpr int slowTempo = 140;
	constexpr int fastTempo = 240;
	constexpr tick_t changeTick = 8; // a few blocks in, so playback runs through the change
	song->setTempo(slowTempo);
	Engine::updateFramesPerTick();
	TempoMap authored;
	authored.setActive(true); // a map with events is only IN FORCE while it is active
	TempoMapEvent faster;
	faster.tick = changeTick;
	faster.hasTempo = true;
	faster.tempo = fastTempo;
	QVERIFY(authored.addEvent(faster));
	const TempoMap mapInForce = authorTempoMap(authored);
	// The map outlives this case in the song, and the loop case after it computes from its own empty
	// map: clear it on the way out, however this function leaves.
	struct ClearMapOnExit
	{
		~ClearMapOnExit()
		{
			Engine::getSong()->tempoMap().edit([](TempoMap& map) {
				map.clear();
				return true;
			});
		}
	} clearMapOnExit;

	song->stop();
	song->playSong();
	seekProjectTo(0); // the earlier segments are part of every position after the change

	EffectChain chain{nullptr};
	const auto key = makeProbeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());

	int blocksAfterChange = 0;
	tick_t lastStartTick = 0;
	std::int64_t lastExpected = 0;
	for (int block = 0; block < 80; ++block)
	{
		// Read BEFORE the period advances the song: that is the block start STAGE 0 captures.
		lastStartTick = song->getPlayPos(Song::PlayMode::Song).getTicks();
		lastExpected = projectFrameAt(mapInForce, lastStartTick);
		renderOnePeriod();
		chunkprobe::ProbeState state{};
		QVERIFY2(driveOneRequest(chain, effect, fpp, &state),
			"the fixture saved an unexpected state layout");
		QVERIFY2(state.projectTimeLast == lastExpected,
			qPrintable(QStringLiteral("block %1 at tick %2: the plug-in was told %3; the elapsed project "
									  "time to that tick is %4, while all %2 ticks at the rate in force "
									  "now would be %5")
					.arg(block)
					.arg(lastStartTick)
					.arg(state.projectTimeLast)
					.arg(lastExpected)
					.arg(static_cast<std::int64_t>(
						static_cast<double>(lastStartTick) * Engine::framesPerTick()))));
		if (lastStartTick > changeTick) { ++blocksAfterChange; }
	}
	QVERIFY2(blocksAfterChange >= 5,
		"the playback never ran past the tempo change: the case has no control");

	// The two candidate answers - elapsed time through the map, and every tick at the rate in force now -
	// differ by what the earlier segment took beyond that rate, so the case separates them.
	const auto scalar = static_cast<std::int64_t>(
		static_cast<double>(lastStartTick) * Engine::framesPerTick());
	const auto difference = scalar > lastExpected ? scalar - lastExpected : lastExpected - scalar;
	QVERIFY2(difference > 500,
		qPrintable(QStringLiteral("the case does not separate the two answers: scalar %1, elapsed %2")
				.arg(scalar)
				.arg(lastExpected)));

	// A block start reached by a seek well past the change: the earlier segment has to be in it, which
	// is the number "every tick at the rate in force now" cannot produce.
	constexpr tick_t afterChangeTick = 384;
	seekProjectTo(afterChangeTick);
	const auto expectedAfterSeek = currentBlockFrame(mapInForce);
	const auto scalarAfterSeek = static_cast<std::int64_t>(
		static_cast<double>(afterChangeTick) * Engine::framesPerTick());
	const auto separation = scalarAfterSeek > expectedAfterSeek
		? scalarAfterSeek - expectedAfterSeek
		: expectedAfterSeek - scalarAfterSeek;
	QVERIFY2(separation > 500,
		qPrintable(QStringLiteral("the seek does not separate the two answers: scalar %1, elapsed %2")
				.arg(scalarAfterSeek)
				.arg(expectedAfterSeek)));
	renderOnePeriod();
	chunkprobe::ProbeState afterSeek{};
	QVERIFY2(driveOneRequest(chain, effect, fpp, &afterSeek),
		"the fixture saved an unexpected state layout");
	QVERIFY2(afterSeek.projectTimeLast == expectedAfterSeek,
		qPrintable(QStringLiteral("tick %1: the plug-in was told %2, the elapsed project time to that "
								  "tick is %3 (all %1 ticks at the rate in force now would be %4)")
				.arg(afterChangeTick)
				.arg(afterSeek.projectTimeLast)
				.arg(expectedAfterSeek)
				.arg(scalarAfterSeek)));
	song->stop();
}

/*! A loop wrap: the project position follows the loop BACK, and the optional continuous clock is
 *  left invalid rather than being filled with a value that jumps backwards. Before round 2 the host
 *  set kContTimeValid on exactly that value, so a plug-in trusting the flag got a clock that ran
 *  backwards at every wrap. */
void Vst3EffectIntegrationTest::testALoopWrapMovesThePositionBackAndLeavesContinuousInvalid()
{
	constexpr f_cnt_t fpp = 48;
	BufferManager::init(fpp);
	Song* const song = Engine::getSong();
	QVERIFY(song != nullptr);
	Engine::updateFramesPerTick();

	Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
	timeline.setLoopPoints(TimePos(0), TimePos(4));
	timeline.setLoopEnabled(true);

	song->stop();
	song->playSong();
	seekProjectTo(0);

	EffectChain chain{nullptr};
	const auto key = makeProbeKey();
	auto* effect = new Vst3Effect{&chain, &key};
	chain.appendEffect(effect);
	QVERIFY(!effect->isCorrupted());

	const TempoMap noMap{};
	const auto loopFrames = projectFrameAt(noMap, 4) - projectFrameAt(noMap, 0);
	bool wrapped = false;
	std::int64_t previousPosition = -1;
	std::int64_t previousContinuous = -1;
	for (int block = 0; block < 24 && !wrapped; ++block)
	{
		renderOnePeriod();
		chunkprobe::ProbeState state{};
		QVERIFY2(driveOneRequest(chain, effect, fpp, &state),
			"the fixture saved an unexpected state layout");
		QVERIFY2(state.projectTimeLast >= 0 && state.projectTimeLast < loopFrames,
			qPrintable(QStringLiteral("block %1 reported %2, outside the %3-frame loop")
					.arg(block)
					.arg(state.projectTimeLast)
					.arg(loopFrames)));
		QVERIFY2(!stateHas(state, Steinberg::Vst::ProcessContext::kContTimeValid),
			"the looping position was advertised as a loop-unwrapped continuous clock");
		QVERIFY2(state.continousTimeLast > previousContinuous,
			"the host's own frame count stopped advancing");
		if (previousPosition >= 0 && state.projectTimeLast < previousPosition) { wrapped = true; }
		previousPosition = state.projectTimeLast;
		previousContinuous = state.continousTimeLast;
	}
	QVERIFY2(wrapped, "24 blocks of a 4-tick loop never wrapped: the case has no control");
	song->stop();
	timeline.setLoopEnabled(false);
}

} // namespace lmms

QTEST_GUILESS_MAIN(lmms::Vst3EffectIntegrationTest)
#include "Vst3EffectIntegrationTest.moc"
