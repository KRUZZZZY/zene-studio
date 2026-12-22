/*
 * AudioPortAudio.cpp - device-class that performs PCM-output via PortAudio
 *
 * Copyright (c) 2008 Csaba Hruska <csaba.hruska/at/gmail.com>
 * Copyright (c) 2010 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include <iostream>

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_PORTAUDIO

#include "AudioEngine.h"
#include "AudioInputPath.h"
#include "AudioPortAudio.h"
#include "CrashReporter.h"

#include <algorithm>
#include "ConfigManager.h"
#include "LcdSpinBox.h"

namespace {
enum class Direction
{
	Input,
	Output
};

constexpr auto tag()
{
	return "audioportaudio";
}

constexpr auto backendAttribute()
{
	return "backend";
}

constexpr auto deviceNameAttribute(Direction direction)
{
	switch (direction)
	{
	case Direction::Input:
		return "inputdevice";
	case Direction::Output:
		return "outputdevice";
	}

	return "";
}

constexpr auto channelsAttribute(Direction direction)
{
	switch (direction)
	{
	case Direction::Input:
		return "inputchannels";
	case Direction::Output:
		return "outputchannels";
	}

	return "";
}

int maxChannels(const PaDeviceInfo* info, Direction direction)
{
	switch (direction)
	{
	case Direction::Input:
		return info->maxInputChannels;
	case Direction::Output:
		return info->maxOutputChannels;
	}

	return 0;
}

//! Tells AudioInputPath the capture state this backend ended up with, so that
//! recordableChannelCount() follows the device PortAudio granted (as JACK and ALSA do).
void publishCapture(const QString& device, int grantedChannels, double rate)
{
	if (grantedChannels > 0)
	{
		auto plan = lmms::AudioInputPath::configuredPlan();
		plan.device = device;
		lmms::AudioInputPath::publishOpen(plan, grantedChannels, static_cast<int>(rate), QStringLiteral("float"));
		return;
	}

	const auto reason = device.isEmpty()
		? QStringLiteral("no PortAudio input device is configured")
		: QStringLiteral("PortAudio input device '%1' was not found").arg(device);
	lmms::AudioInputPath::publishUnavailable(device, reason);
}

//! The capture could not be opened because PortAudio refused: its own text is the reason.
void publishCaptureRefused(const QString& device, PaError error)
{
	lmms::AudioInputPath::publishUnavailable(device, QString::fromUtf8(Pa_GetErrorText(error)));
}

} // namespace

namespace lmms {
AudioPortAudio::AudioPortAudio(bool& successful, AudioEngine* engine)
	: AudioDevice(DEFAULT_CHANNELS, engine)
{
	const auto numDevices = Pa_GetDeviceCount();
	if (numDevices < 0)
	{
		std::cerr << "Pa_GetDeviceCount() failed: " << Pa_GetErrorText(numDevices) << '\n';
		publishCaptureRefused(QString{}, numDevices);
		successful = false;
		return;
	}

	const auto backend = ConfigManager::inst()->value(tag(), backendAttribute());
	
	const auto inputDeviceName = ConfigManager::inst()->value(tag(), deviceNameAttribute(Direction::Input));
	const auto inputDeviceChannels = ConfigManager::inst()->value(tag(), channelsAttribute(Direction::Input)).toInt();

	const auto outputDeviceName = ConfigManager::inst()->value(tag(), deviceNameAttribute(Direction::Output));
	const auto outputDeviceChannels = ConfigManager::inst()->value(tag(), channelsAttribute(Direction::Output)).toInt();

	auto inputDeviceIndex = paNoDevice;
	auto outputDeviceIndex = paNoDevice;

	for (auto i = 0; i < numDevices && (inputDeviceIndex == paNoDevice || outputDeviceIndex == paNoDevice); ++i)
	{
		const auto deviceInfo = Pa_GetDeviceInfo(i);
		const auto hostApiInfo = Pa_GetHostApiInfo(deviceInfo->hostApi);
		if (deviceInfo->name == inputDeviceName && hostApiInfo->name == backend) { inputDeviceIndex = i; }
		if (deviceInfo->name == outputDeviceName && hostApiInfo->name == backend) { outputDeviceIndex = i; }
	}

	const auto sampleRate = engine->baseSampleRate();
	const auto framesPerBuffer = engine->framesPerPeriod();
	const auto inputLatency
		= inputDeviceIndex == paNoDevice ? 0. : Pa_GetDeviceInfo(inputDeviceIndex)->defaultLowInputLatency;
	const auto outputLatency
		= outputDeviceIndex == paNoDevice ? 0. : Pa_GetDeviceInfo(outputDeviceIndex)->defaultLowOutputLatency;

	const auto inputParameters = PaStreamParameters {
		.device = inputDeviceIndex,
		.channelCount = inputDeviceChannels,
		.sampleFormat = paFloat32,
		.suggestedLatency = inputLatency,
		.hostApiSpecificStreamInfo = nullptr
	};
	
	const auto outputParameters = PaStreamParameters {
		.device = outputDeviceIndex,
		.channelCount = outputDeviceChannels,
		.sampleFormat = paFloat32,
		.suggestedLatency = outputLatency,
		.hostApiSpecificStreamInfo = nullptr
	};

	const auto inputParametersPtr = inputDeviceIndex == paNoDevice ? nullptr : &inputParameters; 
	const auto outputParametersPtr = outputDeviceIndex == paNoDevice ? nullptr : &outputParameters;
	auto err = Pa_IsFormatSupported(inputParametersPtr, outputParametersPtr, sampleRate);

	if (err != paFormatIsSupported)
	{
		std::cerr << "Pa_IsFormatSupported() failed: " << Pa_GetErrorText(err) << '\n';
		publishCaptureRefused(inputDeviceName, err);
		successful = false;
		return;
	}

	err = Pa_OpenStream(&m_paStream, inputParametersPtr, outputParametersPtr, sampleRate, framesPerBuffer, paNoFlag,
		&AudioPortAudio::processCallback, this);
	
	if (err != paNoError)
	{
		std::cerr << "Pa_OpenStream() failed: " << Pa_GetErrorText(err) << '\n';
		publishCaptureRefused(inputDeviceName, err);
		successful = false;
		return;
	}

	successful = true;
	setSampleRate(sampleRate);
	setChannels(outputDeviceChannels);
	// new-p10-491-port: an input-only stream (null output parameter) passes a null
	// output buffer to the callback. Size the discard buffer here, off the audio
	// thread, so the callback renders into it instead of dereferencing null.
	m_inputOnly = outputParametersPtr == nullptr;
	if (m_inputOnly) { m_discardOutput.assign(static_cast<std::size_t>(framesPerBuffer * outputDeviceChannels), 0.f); }
	// R2.3: the input stream was opened and its block discarded; it now reaches the engine
	// through the shared capture publisher.
	m_inputChannels = inputParametersPtr != nullptr ? inputDeviceChannels : 0;
	m_supportsCapture = m_inputChannels > 0;
	if (m_supportsCapture) { prepareCapture(static_cast<f_cnt_t>(std::max<unsigned long>(framesPerBuffer, 1))); }
	publishCapture(inputDeviceName, m_inputChannels, sampleRate);
}

f_cnt_t AudioPortAudio::inputLatencyFrames() const
{
	const PaStreamInfo* info = m_paStream != nullptr ? Pa_GetStreamInfo(m_paStream) : nullptr;
	return info != nullptr && m_inputChannels > 0 ? static_cast<f_cnt_t>(info->inputLatency * info->sampleRate) : 0;
}

f_cnt_t AudioPortAudio::outputLatencyFrames() const
{
	const PaStreamInfo* info = m_paStream != nullptr ? Pa_GetStreamInfo(m_paStream) : nullptr;
	return info != nullptr ? static_cast<f_cnt_t>(info->outputLatency * info->sampleRate) : 0;
}

AudioPortAudio::~AudioPortAudio()
{
	stopProcessing();
	Pa_CloseStream(m_paStream);
	// Only a capture that was published as open is closed here: a device that never opened
	// keeps the reason it was refused for.
	if (m_supportsCapture) { AudioInputPath::publishClosed(QStringLiteral("closed")); }
}

void AudioPortAudio::startProcessingImpl()
{
	Pa_StartStream(m_paStream);
}

void AudioPortAudio::stopProcessingImpl()
{
	Pa_StopStream(m_paStream);
}

int AudioPortAudio::processCallback(const void* input, void* output, unsigned long frameCount,
	const PaStreamCallbackTimeInfo*, PaStreamCallbackFlags, void* userData)
{
	crashreporter::installAlternateStackForCurrentThread();
	const auto device = static_cast<AudioPortAudio*>(userData);
	const auto channels = device->channels();
	// new-p10-491-port: an input-only stream passes a null output buffer. Render into
	// the pre-sized discard buffer instead, so the engine still advances and its
	// capture staging is drained; nothing here allocates or can exceed the sizing.
	const auto outputBuffer = output != nullptr ? reinterpret_cast<float*>(output) : device->m_discardOutput.data();
	const auto outputSamples = output != nullptr ? frameCount * channels
		: static_cast<unsigned long>(device->m_discardOutput.size());

	if (!device->isRunning())
	{
		if (outputBuffer != nullptr) { std::fill_n(outputBuffer, outputSamples, 0.f); }
		return paComplete;
	}

	device->audioEngine()->renderNextBuffer({outputBuffer, channels, static_cast<f_cnt_t>(frameCount)});
	// After the render, as JACK does: this block is read by the next one (the staging term
	// AudioEngine::recordingLatencyFrames counts).
	if (input != nullptr && device->m_inputChannels > 0)
	{
		device->publishCaptured(static_cast<const float*>(input), device->m_inputChannels, static_cast<f_cnt_t>(frameCount));
	}
	return paContinue;
}
} // namespace lmms

namespace lmms::gui {

class AudioPortAudioSetupWidget::DeviceSelectorWidget : public QGroupBox
{
public:
	DeviceSelectorWidget(const QString& deviceLabel, Direction direction, QWidget* parent = nullptr)
		: QGroupBox{parent}
		, m_deviceComboBox{new QComboBox{this}}
		, m_channelSpinBox{new LcdSpinBox{1, this}}
		, m_direction(direction)
	{
		m_channelSpinBox->setModel(&m_channelModel);

		const auto layout = new QFormLayout{this};
		layout->addRow(deviceLabel, m_deviceComboBox);
		layout->addRow(tr("Channels"), m_channelSpinBox);

		connect(m_deviceComboBox, qOverload<int>(&QComboBox::currentIndexChanged), this,
			[this](int index) { refreshChannels(m_deviceComboBox->itemData(index).toInt()); });
	}

	void refreshFromConfig(PaHostApiIndex backendIndex)
	{
		using namespace lmms;

		m_deviceComboBox->clear();

		for (auto i = 0, deviceCount = Pa_GetDeviceCount(); i < deviceCount; ++i)
		{
			const auto deviceInfo = Pa_GetDeviceInfo(i);

			if (maxChannels(deviceInfo, m_direction) > 0 && deviceInfo->hostApi == backendIndex)
			{
				m_deviceComboBox->addItem(deviceInfo->name, i);
			}
		}

		const auto selectedDeviceName = ConfigManager::inst()->value(tag(), deviceNameAttribute(m_direction));
		const auto selectedDeviceIndex = std::max(0, m_deviceComboBox->findText(selectedDeviceName));
		m_deviceComboBox->setCurrentIndex(selectedDeviceIndex);
	}

	void refreshChannels(PaDeviceIndex deviceIndex)
	{
		const auto maxChannelCount = maxChannels(Pa_GetDeviceInfo(deviceIndex), m_direction);
		const auto channelCount = ConfigManager::inst()->value(tag(), channelsAttribute(m_direction)).toInt();
		m_channelModel.setRange(1, maxChannelCount);
		m_channelModel.setValue(channelCount == 0 ? DEFAULT_CHANNELS : channelCount);
		m_channelSpinBox->setNumDigits(QString::number(maxChannelCount).length());
	}

	void saveToConfig()
	{
		ConfigManager::inst()->setValue(tag(), deviceNameAttribute(m_direction), m_deviceComboBox->currentText());
		ConfigManager::inst()->setValue(tag(), channelsAttribute(m_direction), QString::number(m_channelModel.value()));
	}

private:
	QComboBox* m_deviceComboBox = nullptr;
	LcdSpinBox* m_channelSpinBox = nullptr;
	IntModel m_channelModel;
	Direction m_direction;
};

AudioPortAudioSetupWidget::AudioPortAudioSetupWidget(QWidget* parent)
	: AudioDeviceSetupWidget{AudioPortAudio::name(), parent}
	, m_backendComboBox{new QComboBox{this}}
	, m_inputDevice{new DeviceSelectorWidget{tr("Input device"), Direction::Input}}
	, m_outputDevice(new DeviceSelectorWidget{tr("Output device"), Direction::Output})
{
	constexpr auto formVerticalSpacing = 10;
	const auto form = new QFormLayout{this};
	form->setRowWrapPolicy(QFormLayout::WrapLongRows);
	form->setVerticalSpacing(formVerticalSpacing);

	form->addRow(tr("Backend"), m_backendComboBox);
	form->addRow(m_outputDevice);
	form->addRow(m_inputDevice);

	connect(m_backendComboBox, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
		m_inputDevice->refreshFromConfig(m_backendComboBox->itemData(index).toInt());
		m_outputDevice->refreshFromConfig(m_backendComboBox->itemData(index).toInt());
	});

}

void AudioPortAudioSetupWidget::show()
{
	static auto s_initGuard = detail::PortAudioInitializationGuard{};

	if (m_backendComboBox->count() == 0)
	{
		for (auto i = 0, backendCount = Pa_GetHostApiCount(); i < backendCount; ++i)
		{
			m_backendComboBox->addItem(Pa_GetHostApiInfo(i)->name, i);
		}

		const auto selectedBackendName = ConfigManager::inst()->value(tag(), backendAttribute());
		const auto selectedBackendIndex = std::max(0, m_backendComboBox->findText(selectedBackendName));
		m_backendComboBox->setCurrentIndex(selectedBackendIndex);
	}

	AudioDeviceSetupWidget::show();
}

void AudioPortAudioSetupWidget::saveSettings()
{
	ConfigManager::inst()->setValue(tag(), backendAttribute(), m_backendComboBox->currentText());
	m_inputDevice->saveToConfig();
	m_outputDevice->saveToConfig();
}
} // namespace lmms::gui

#endif // LMMS_HAVE_PORTAUDIO
