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

PaError Pa_OpenStream(PaStream** stream, const PaStreamParameters*, const PaStreamParameters*, double,
	unsigned long, PaStreamFlags, PaStreamCallback*, void*)
{
	if (openStreamResult == paNoError) { *stream = &fakeStreamStorage; }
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
};

QTEST_GUILESS_MAIN(AudioPortAudioInputPathTest)

#include "AudioPortAudioInputPathTest.moc"
