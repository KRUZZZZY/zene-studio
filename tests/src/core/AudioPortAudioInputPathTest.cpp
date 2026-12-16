/*
 * AudioPortAudioInputPathTest.cpp - PortAudio publishes its capture through AudioInputPath
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
 * 02110-1301 USA.
 */

// Cluster 5463. A PortAudio input that opened used to leave AudioInputPath without a device,
// so recordableChannelCount() kept the no-device default (2) and a record route selecting
// channel 2 or 3 of a four-channel input was refused. PortAudio is faked below (the program's
// own Pa_* definitions win over the library's), so the test needs no sound hardware. It is
// registered only when PortAudio is built (tests/CMakeLists.txt).

#include "AudioEngine.h"
#include "AudioInputPath.h"
#include "AudioPortAudio.h"
#include "ConfigManager.h"
#include "Engine.h"

#include <QtTest>

#include <portaudio.h>

#include <array>
#include <vector>

using namespace lmms;

namespace
{

constexpr int FakeApi = 0;
constexpr PaDeviceIndex FakeInput = 0;
constexpr PaDeviceIndex FakeOutput = 1;

PaError isFormatSupportedResult = paFormatIsSupported;
PaError openStreamResult = paNoError;

const PaHostApiInfo& fakeApi()
{
	static const PaHostApiInfo info = [] {
		PaHostApiInfo i{};
		i.name = "FakeApi";
		return i;
	}();
	return info;
}

const std::array<PaDeviceInfo, 2>& fakeDevices()
{
	static const std::array<PaDeviceInfo, 2> devices = [] {
		std::array<PaDeviceInfo, 2> d{};
		d[FakeInput].name = "Fake Input";
		d[FakeInput].hostApi = FakeApi;
		d[FakeInput].maxInputChannels = 8;
		d[FakeOutput].name = "Fake Output";
		d[FakeOutput].hostApi = FakeApi;
		d[FakeOutput].maxOutputChannels = 2;
		return d;
	}();
	return devices;
}

int fakeStreamStorage = 0;

//! What the last Pa_OpenStream call was handed (test seam: lets a case inspect public
//! behaviour of the opened stream without sound hardware). The fake callback is kept so
//! a case can drive exactly what PortAudio would drive for that stream shape.
PaStreamCallback* fakeStreamCallback = nullptr;
void* fakeStreamUserData = nullptr;
const PaStreamParameters* fakeOpenInputParameters = nullptr;
const PaStreamParameters* fakeOpenOutputParameters = nullptr;
std::vector<PaStreamParameters> fakeOpenParametersStorage;

void configure(const QString& inputDevice, int inputChannels)
{
	const auto config = ConfigManager::inst();
	config->setValue("audioportaudio", "backend", "FakeApi");
	config->setValue("audioportaudio", "inputdevice", inputDevice);
	config->setValue("audioportaudio", "inputchannels", QString::number(inputChannels));
	config->setValue("audioportaudio", "outputdevice", "Fake Output");
	config->setValue("audioportaudio", "outputchannels", "2");
}

} // namespace

extern "C" {

PaError Pa_Initialize(void) { return paNoError; }
PaError Pa_Terminate(void) { return paNoError; }
PaDeviceIndex Pa_GetDeviceCount(void) { return static_cast<PaDeviceIndex>(fakeDevices().size()); }
const PaDeviceInfo* Pa_GetDeviceInfo(PaDeviceIndex device) { return &fakeDevices().at(static_cast<size_t>(device)); }
const PaHostApiInfo* Pa_GetHostApiInfo(PaHostApiIndex) { return &fakeApi(); }
const char* Pa_GetErrorText(PaError) { return "fake portaudio error"; }

PaError Pa_IsFormatSupported(const PaStreamParameters*, const PaStreamParameters*, double)
{
	return isFormatSupportedResult;
}

PaError Pa_OpenStream(PaStream** stream, const PaStreamParameters* inputParameters,
	const PaStreamParameters* outputParameters, double, unsigned long, PaStreamFlags,
	PaStreamCallback* callback, void* userData)
{
	if (openStreamResult == paNoError)
	{
		*stream = &fakeStreamStorage;
		fakeStreamCallback = callback;
		fakeStreamUserData = userData;
		// Keep copies: the arguments point at the constructor's locals.
		fakeOpenParametersStorage.clear();
		fakeOpenInputParameters = nullptr;
		fakeOpenOutputParameters = nullptr;
		if (inputParameters != nullptr)
		{
			fakeOpenParametersStorage.push_back(*inputParameters);
			fakeOpenInputParameters = &fakeOpenParametersStorage.back();
		}
		if (outputParameters != nullptr)
		{
			fakeOpenParametersStorage.push_back(*outputParameters);
			fakeOpenOutputParameters = &fakeOpenParametersStorage.back();
		}
	}
	return openStreamResult;
}

PaError Pa_CloseStream(PaStream*) { return paNoError; }
PaError Pa_StartStream(PaStream*) { return paNoError; }
PaError Pa_StopStream(PaStream*) { return paNoError; }
const PaStreamInfo* Pa_GetStreamInfo(PaStream*) { return nullptr; }

} // extern "C"

class AudioPortAudioInputPathTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
	}

	void cleanupTestCase() { Engine::destroy(); }

	void init()
	{
		isFormatSupportedResult = paFormatIsSupported;
		openStreamResult = paNoError;
		fakeStreamCallback = nullptr;
		fakeStreamUserData = nullptr;
		fakeOpenInputParameters = nullptr;
		fakeOpenOutputParameters = nullptr;
	}

	//! Drives one stream callback exactly as PortAudio would: @a inputFrames float
	//! samples in, @a output pointing at @a outputFrames samples (or null). Stores the
	//! callback's return in @a result so the caller can QCOMPARE it.
	void driveCallback(const float* input, unsigned long inputFrames, float* output, unsigned long outputFrames,
		int& result)
	{
		QVERIFY(fakeStreamCallback != nullptr);
		const auto frameCount = std::max(inputFrames, outputFrames);
		result = fakeStreamCallback(input, output, frameCount, nullptr, 0, fakeStreamUserData);
	}

	//! Renders periods until the engine's input bus carries @a value (or the period
	//! budget runs out): the staged capture is drained one render behind the callback
	//! that published it (AudioEngine::swapBuffers / drainCaptureStages), so a single
	//! immediate read would look at the wrong double-buffer half.
	bool inputBusCarriesWithin(float value, int periods)
	{
		auto& engine = *Engine::audioEngine();
		for (int period = 0; period < periods; ++period)
		{
			engine.renderNextPeriod();
			const auto* bus = engine.inputBuffer();
			if (bus == nullptr) { continue; }
			const auto frames = engine.framesPerPeriod();
			for (f_cnt_t frame = 0; frame < frames; ++frame)
			{
				if (bus[static_cast<std::size_t>(frame)][0] == value && bus[static_cast<std::size_t>(frame)][1] == value) { return true; }
			}
		}
		return false;
	}

	//! A four-channel input that opened is what a record route can select from, and closing
	//! it takes that back; a wider reopen is published again.
	void openFourChannelInputIsPublishedAndClosed()
	{
		configure("Fake Input", 4);
		{
			bool successful = false;
			AudioPortAudio device(successful, Engine::audioEngine());
			QVERIFY(successful);

			const auto live = AudioInputPath::live();
			QVERIFY2(live.captureCapable, "PortAudio implements capture but did not say so");
			QVERIFY2(live.open, "the open PortAudio input was not published");
			QCOMPARE(live.channels, 4);
			QCOMPARE(live.device, QString{"Fake Input"});
			QVERIFY(live.reason.isEmpty());
			QCOMPARE(AudioInputPath::recordableChannelCount(), 4);
		}
		QVERIFY2(!AudioInputPath::live().open, "the closed PortAudio input is still published as open");
		QCOMPARE(AudioInputPath::recordableChannelCount(), AudioInputPath::DefaultChannels);

		configure("Fake Input", 6);
		{
			bool successful = false;
			AudioPortAudio device(successful, Engine::audioEngine());
			QVERIFY(successful);
			QCOMPARE(AudioInputPath::recordableChannelCount(), 6);
		}
		QCOMPARE(AudioInputPath::recordableChannelCount(), AudioInputPath::DefaultChannels);
	}

	//! An output-only setup has no capture: that is reported as "capture unavailable" with a
	//! reason, not left as a stale four-channel state from an earlier device.
	void noInputDeviceIsPublishedAsUnavailable()
	{
		configure("Fake Input", 4);
		{
			bool successful = false;
			AudioPortAudio first(successful, Engine::audioEngine());
			QVERIFY(successful);
		}
		configure("No Such Device", 0);
		bool successful = false;
		AudioPortAudio device(successful, Engine::audioEngine());
		QVERIFY(successful);

		const auto live = AudioInputPath::live();
		QVERIFY(live.captureCapable);
		QVERIFY(!live.open);
		QVERIFY2(!live.reason.isEmpty(), "capture is unavailable but no reason is reported");
		QCOMPARE(live.channels, 0);
		QCOMPARE(AudioInputPath::recordableChannelCount(), AudioInputPath::DefaultChannels);
	}

	//! A stream the host refuses to open is reported with PortAudio's own text, and destroying
	//! the failed device does not overwrite it with a plain "closed".
	void refusedStreamIsPublishedWithItsReason()
	{
		configure("Fake Input", 4);
		openStreamResult = paInvalidDevice;
		{
			bool successful = true;
			AudioPortAudio device(successful, Engine::audioEngine());
			QVERIFY(!successful);
		}
		const auto live = AudioInputPath::live();
		QVERIFY(live.captureCapable);
		QVERIFY(!live.open);
		QVERIFY2(live.reason.contains("fake portaudio error"), qPrintable(live.reason));
		QCOMPARE(AudioInputPath::recordableChannelCount(), AudioInputPath::DefaultChannels);
	}

	//! new-p10-491-port: an input-only stream (the configured output device no longer
	//! matches, so Pa_OpenStream gets a null output parameter and PortAudio passes a
	//! null output buffer to the callback) still renders, publishes its capture, and
	//! never dereferences the null buffer - stopped or running.
	void inputOnlyStreamDoesNotDereferenceNullOutput()
	{
		configure("Fake Input", 2);
		ConfigManager::inst()->setValue("audioportaudio", "outputdevice", "No Such Output Device");
		ConfigManager::inst()->setValue("audioportaudio", "outputchannels", "2");

		bool successful = false;
		AudioPortAudio device(successful, Engine::audioEngine());
		QVERIFY2(successful, "an input-only PortAudio stream refused to open");
		QVERIFY2(fakeOpenOutputParameters == nullptr, "the fake stream did not record an input-only open");
		QVERIFY2(fakeOpenInputParameters != nullptr, "the fake stream did not record an input side");

		const auto live = AudioInputPath::live();
		QVERIFY(live.captureCapable);
		QVERIFY(live.open);
		QCOMPARE(live.channels, 2);
		QCOMPARE(live.device, QString{"Fake Input"});

		const auto framesPerPeriod = static_cast<unsigned long>(Engine::audioEngine()->framesPerPeriod());
		const std::vector<float> inputBlock(static_cast<std::size_t>(framesPerPeriod * 2), 0.5f);
		const auto capturedBefore = AudioInputPath::live().framesCaptured;

		// Stopped: the callback must silence nothing (there is no output buffer) and
		// must not dereference the null buffer.
		int result = -1;
		driveCallback(inputBlock.data(), framesPerPeriod, nullptr, 0, result);
		QCOMPARE(result, paComplete);
		QCOMPARE(AudioInputPath::live().framesCaptured, capturedBefore);

		// Running: the engine advances over a discard buffer and the block is captured.
		device.startProcessing();
		driveCallback(inputBlock.data(), framesPerPeriod, nullptr, 0, result);
		QCOMPARE(result, paContinue);
		QCOMPARE(AudioInputPath::live().framesCaptured, capturedBefore + framesPerPeriod);

		// The capture reached the engine's input bus (the record routes read it there).
		QVERIFY2(inputBusCarriesWithin(0.5f, 4), "the input-only block never reached the engine input bus");

		device.stopProcessing();
	}

	//! The sibling direction: an output-only stream (no input device configured) passes
	//! a null input buffer; the output half renders normally and nothing is captured.
	void outputOnlyStreamIgnoresNullInput()
	{
		configure("No Such Device", 0);

		bool successful = false;
		AudioPortAudio device(successful, Engine::audioEngine());
		QVERIFY(successful);
		QVERIFY2(fakeOpenInputParameters == nullptr, "the fake stream did not record an output-only open");
		QVERIFY2(fakeOpenOutputParameters != nullptr, "the fake stream did not record an output side");

		const auto framesPerPeriod = static_cast<unsigned long>(Engine::audioEngine()->framesPerPeriod());
		std::vector<float> outputBlock(static_cast<std::size_t>(framesPerPeriod * 2), -1.f);
		const auto capturedBefore = AudioInputPath::live().framesCaptured;

		device.startProcessing();
		int result = -1;
		driveCallback(nullptr, 0, outputBlock.data(), framesPerPeriod, result);
		QCOMPARE(result, paContinue);
		QCOMPARE(AudioInputPath::live().framesCaptured, capturedBefore);

		device.stopProcessing();
	}

	//! The ordinary duplex stream is untouched by the input-only handling: a real
	//! output block is rendered into and the input block is captured.
	void duplexStreamRendersAndCaptures()
	{
		configure("Fake Input", 2);

		bool successful = false;
		AudioPortAudio device(successful, Engine::audioEngine());
		QVERIFY(successful);
		QVERIFY2(fakeOpenInputParameters != nullptr && fakeOpenOutputParameters != nullptr,
			"the fake stream did not record a duplex open");

		const auto framesPerPeriod = static_cast<unsigned long>(Engine::audioEngine()->framesPerPeriod());
		const std::vector<float> inputBlock(static_cast<std::size_t>(framesPerPeriod * 2), 0.25f);
		std::vector<float> outputBlock(static_cast<std::size_t>(framesPerPeriod * 2), -1.f);
		const auto capturedBefore = AudioInputPath::live().framesCaptured;

		device.startProcessing();
		int result = -1;
		driveCallback(inputBlock.data(), framesPerPeriod, outputBlock.data(), framesPerPeriod, result);
		QCOMPARE(result, paContinue);
		QCOMPARE(AudioInputPath::live().framesCaptured, capturedBefore + framesPerPeriod);
		QVERIFY2(std::any_of(outputBlock.begin(), outputBlock.end(), [](float v) { return v != -1.f; }),
			"the duplex callback never rendered into the output buffer");

		device.stopProcessing();
	}
};

QTEST_GUILESS_MAIN(AudioPortAudioInputPathTest)

#include "AudioPortAudioInputPathTest.moc"
