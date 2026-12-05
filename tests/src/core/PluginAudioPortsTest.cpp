/*
 * PluginAudioPortsTest.cpp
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

#include "AudioBus.h"
#include "AudioPorts.h"
#include "AudioPortsSettings.h"
#include "PluginAudioPorts.h"

#include <QtTest>
#include <QDomDocument>
#include <QDomElement>

#include <array>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

#include "AudioEngine.h"
#include "Engine.h"
#include "SampleFrame.h"
#include "../../../plugins/Xpressive/ExprSynth.h"

using namespace lmms;

namespace
{

//! Stereo 2x2 processor with interleaved, in-place buffers. This is the only
//! combination for which `sampleFrameCompatible()` is true.
constexpr auto InterleavedStereo = AudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = true,
	.inputs = 2,
	.outputs = 2,
	.inplace = true,
	.buffered = true,
};

static_assert(Validate<InterleavedStereo>{}(), "test settings must be valid");
static_assert(InterleavedStereo.sampleFrameCompatible());

//! Mono in-place processor, used to reach the 1-channel `channelName` cases.
constexpr auto MonoInplace = AudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = false,
	.inputs = 1,
	.outputs = 1,
	.inplace = true,
	.buffered = true,
};

//! 4x4 in-place processor, used to reach the generic `channelName` cases.
constexpr auto QuadInplace = AudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = false,
	.inputs = 4,
	.outputs = 4,
	.inplace = true,
	.buffered = true,
};

//! Dynamic-channel-count planar processor, used to exercise the buffer update
//! notification path (`bufferPropertiesChanging`).
constexpr auto DynamicPlanar = AudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = false,
	.inputs = DynamicChannelCount,
	.outputs = DynamicChannelCount,
	.inplace = false,
	.buffered = true,
};

//! Dynamic-channel-count planar in-place processor. Its in-place view is `max(in, out)` channels
//! wide, so the buffer `send()` writes is also the buffer the processor reads - even when the
//! runtime input count drops to zero.
constexpr auto DynamicInplacePlanar = AudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = false,
	.inputs = DynamicChannelCount,
	.outputs = DynamicChannelCount,
	.inplace = true,
	.buffered = true,
};

static_assert(Validate<MonoInplace>{}(), "test settings must be valid");
static_assert(Validate<QuadInplace>{}(), "test settings must be valid");
static_assert(Validate<DynamicPlanar>{}(), "test settings must be valid");
static_assert(Validate<DynamicInplacePlanar>{}(), "test settings must be valid");

//! new-p10-490: a statically sized processor's buffer writes one access-buffer slot per
//! channel of the counts it is handed (`PluginAudioPortsBuffer::updateBuffers()`), and that
//! array is exactly `inputs + outputs` pointers wide. Counts a project file chose above the
//! compile-time settings therefore have nowhere to land - which is why the model must not
//! take them, not merely why they look wrong.
static_assert(std::is_same_v<detail::AccessBufferType<QuadInplace>, std::array<float*, 8>>,
	"a 4x4 planar processor's access buffer holds exactly 4 + 4 channel pointers");

using InterleavedStereoPorts = PluginAudioPorts<InterleavedStereo>;

//! Single stereo track-channel pair, interleaved, backed by owned storage.
class TestBus
{
public:
	explicit TestBus(f_cnt_t frames)
		: m_storage(static_cast<std::size_t>(frames))
		, m_pointers{m_storage.data()}
		, m_bus{m_pointers.data(), 1, frames}
	{
	}

	auto audioBus() -> AudioBus& { return m_bus; }

	void setAll(float left, float right)
	{
		for (auto& frame : m_storage)
		{
			frame = SampleFrame{left, right};
		}
	}

	auto left(f_cnt_t frame) const -> float { return m_storage[frame].left(); }
	auto right(f_cnt_t frame) const -> float { return m_storage[frame].right(); }

private:
	std::vector<SampleFrame> m_storage;
	std::array<SampleFrame*, 1> m_pointers{};
	AudioBus m_bus;
};

//! Pins of the interleaved input matrix, addressed the way `send()` reads them.
void setInputPins(InterleavedStereoPorts& ports, std::uint8_t pins)
{
	ports.in().setPin(0, 0, (pins & 0b1000) != 0); // track 0 -> processor 0
	ports.in().setPin(1, 0, (pins & 0b0100) != 0); // track 1 -> processor 0
	ports.in().setPin(0, 1, (pins & 0b0010) != 0); // track 0 -> processor 1
	ports.in().setPin(1, 1, (pins & 0b0001) != 0); // track 1 -> processor 1
}

//! Pins of the interleaved output matrix, addressed the way `receive()` reads them.
void setOutputPins(InterleavedStereoPorts& ports, std::uint8_t pins)
{
	ports.out().setPin(0, 0, (pins & 0b1000) != 0); // processor 0 -> track 0
	ports.out().setPin(0, 1, (pins & 0b0100) != 0); // processor 1 -> track 0
	ports.out().setPin(1, 0, (pins & 0b0010) != 0); // processor 0 -> track 1
	ports.out().setPin(1, 1, (pins & 0b0001) != 0); // processor 1 -> track 1
}

//! new-p10-490: hands @a model the `<pins>` block a project file carries for a processor of
//! the given port counts, one pin in each matrix - what the plugin's own saveSettings()
//! writes and what AudioPortSerializer::loadSettings() reads back.
auto loadPins(AudioPortsModel& model, int inputs, int outputs) -> bool
{
	QDomDocument doc;
	const auto text = QStringLiteral(
		"<audioengine><pins inputs=\"%1\" outputs=\"%2\">"
		"<in_matrix c1_1=\"true\" c1_2=\"true\"/>"
		"<out_matrix c2_1=\"true\"/></pins></audioengine>")
		.arg(inputs)
		.arg(outputs);
	if (!doc.setContent(text)) { return false; }
	model.loadSettings(doc.documentElement());
	return true;
}

//! An `AudioPorts` implementation without buffers, to reach the "no buffers" path.
template<AudioPortsSettings settings>
class NullBufferPorts : public AudioPorts<settings>
{
public:
	using AudioPorts<settings>::AudioPorts;

	auto buffers() -> typename AudioPorts<settings>::Buffer* override { return nullptr; }

	auto channelName(ch_cnt_t, bool) const -> QString override { return QStringLiteral("null"); }

private:
	void bufferPropertiesChanging(ch_cnt_t, ch_cnt_t, f_cnt_t) override {}
};

} // namespace

class PluginAudioPortsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void waveSampleCannotBeCopied()
	{
		QVERIFY(!std::is_copy_constructible_v<WaveSample>);
		QVERIFY(!std::is_copy_assignable_v<WaveSample>);
	}

	void exprFrontDoesNotShareOwnedData()
	{
		QVERIFY(!std::is_copy_constructible_v<ExprFront>);
		QVERIFY(!std::is_copy_assignable_v<ExprFront>);
	}

	void interleavedBufferLifecycle()
	{
		InterleavedStereoPorts ports{false};

		// Buffers exist but are not initialized until init() runs
		QVERIFY(ports.buffers() != nullptr);
		QCOMPARE(ports.buffers()->initialized(), false);
		QCOMPARE(ports.active(), false);

		// Const accessors (constBuffers() and model() const)
		const InterleavedStereoPorts& constPorts = ports;
		QCOMPARE(constPorts.constBuffers()->initialized(), false);
		QCOMPARE(constPorts.active(), false);
		QCOMPARE(constPorts.model().in().channelCount(), ch_cnt_t{2});
		QCOMPARE(constPorts.model().out().channelCount(), ch_cnt_t{2});

		ports.init();

		const auto frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(frames > 0);
		QCOMPARE(ports.buffers()->initialized(), true);
		QCOMPARE(ports.buffers()->frames(), frames);
		QCOMPARE(ports.active(), true);

		auto inOut = ports.buffers()->inputOutput();
		QCOMPARE(inOut.channels(), ch_cnt_t{2});
		QCOMPARE(inOut.frames(), frames);

		// The interleaved view really points at the buffer
		inOut.data()[0] = 0.5f;
		QCOMPARE(inOut.data()[0], 0.5f);
	}

	void channelNamesFollowChannelCount()
	{
		// 2 channels: per-side names
		InterleavedStereoPorts stereo{false};
		QCOMPARE(stereo.channelName(0, true), QStringLiteral("Plugin Out L"));
		QCOMPARE(stereo.channelName(1, true), QStringLiteral("Plugin Out R"));
		QCOMPARE(stereo.channelName(0, false), QStringLiteral("Plugin In L"));
		QCOMPARE(stereo.channelName(1, false), QStringLiteral("Plugin In R"));

		// 1 channel: singular names
		PluginAudioPorts<MonoInplace> mono{false};
		QCOMPARE(mono.channelName(0, true), QStringLiteral("Plugin Out"));
		QCOMPARE(mono.channelName(0, false), QStringLiteral("Plugin In"));

		// More than 2 channels: numbered names
		PluginAudioPorts<QuadInplace> quad{false};
		QCOMPARE(quad.channelName(0, true), QStringLiteral("Plugin Out 1"));
		QCOMPARE(quad.channelName(2, true), QStringLiteral("Plugin Out 3"));
		QCOMPARE(quad.channelName(0, false), QStringLiteral("Plugin In 1"));
		QCOMPARE(quad.channelName(3, false), QStringLiteral("Plugin In 4"));
	}

	void sendRoutesAllPinCombinations()
	{
		InterleavedStereoPorts ports{false};
		ports.init();
		QCOMPARE(ports.active(), true);

		const auto frames = Engine::audioEngine()->framesPerPeriod();
		constexpr auto busL = 1.0f;
		constexpr auto busR = 2.0f;

		// No output pins: the receive step must not modify the bus
		setOutputPins(ports, 0);

		for (std::uint8_t pins = 0; pins < 16; ++pins)
		{
			setInputPins(ports, pins);

			TestBus bus{frames};
			bus.setAll(busL, busR);

			std::array<float, 2> processorInput{-1.0f, -1.0f};
			auto router = ports.getRouter();
			const auto status = router.process(bus.audioBus(), [&](auto inOut) {
				processorInput[0] = inOut.data()[0];
				processorInput[1] = inOut.data()[1];
				return ProcessStatus::Continue;
			});

			QCOMPARE(status, ProcessStatus::Continue);

			// Processor 0 sums the track channels whose pins are in the high
			// nibble, processor 1 those in the low nibble
			const auto expectedProcessor0 = (pins & 0b1000 ? busL : 0.0f) + (pins & 0b0100 ? busR : 0.0f);
			const auto expectedProcessor1 = (pins & 0b0010 ? busL : 0.0f) + (pins & 0b0001 ? busR : 0.0f);
			QCOMPARE(processorInput[0], expectedProcessor0);
			QCOMPARE(processorInput[1], expectedProcessor1);

			// The bus is untouched because no output pins are set
			QCOMPARE(bus.left(0), busL);
			QCOMPARE(bus.right(0), busR);
		}
	}

	void receiveRoutesAllPinCombinations()
	{
		InterleavedStereoPorts ports{false};
		ports.init();
		QCOMPARE(ports.active(), true);

		const auto frames = Engine::audioEngine()->framesPerPeriod();
		constexpr auto busL = 1.0f;
		constexpr auto busR = 2.0f;
		constexpr auto processorOutL = 10.0f;
		constexpr auto processorOutR = 20.0f;

		// No input pins: the processor inputs are all zero, so the buffer that
		// the process function writes is fully under test control
		setInputPins(ports, 0);

		for (std::uint8_t pins = 0; pins < 16; ++pins)
		{
			setOutputPins(ports, pins);

			TestBus bus{frames};
			bus.setAll(busL, busR);

			std::array<float, 2> processorInput{-1.0f, -1.0f};
			auto router = ports.getRouter();
			const auto status = router.process(bus.audioBus(), [&](auto inOut) {
				processorInput[0] = inOut.data()[0];
				processorInput[1] = inOut.data()[1];
				for (f_cnt_t frame = 0; frame < inOut.frames(); ++frame)
				{
					inOut.data()[frame * 2] = processorOutL;
					inOut.data()[frame * 2 + 1] = processorOutR;
				}
				return ProcessStatus::Continue;
			});

			QCOMPARE(status, ProcessStatus::Continue);

			// No input pins: the processor inputs are all zero
			QCOMPARE(processorInput[0], 0.0f);
			QCOMPARE(processorInput[1], 0.0f);

			// Track channel 0 is fed by the pins in bits 3 and 2, track channel
			// 1 by the pins in bits 1 and 0; an unconnected track channel keeps
			// the value it had before processing
			const auto leftPins = static_cast<std::uint8_t>(pins >> 2);
			const auto rightPins = static_cast<std::uint8_t>(pins & 0b0011);

			const auto expectedLeft = leftPins == 0b11 ? processorOutL + processorOutR
				: leftPins == 0b01                   ? processorOutR
				: leftPins == 0b10                   ? processorOutL
													 : busL;
			const auto expectedRight = rightPins == 0b11 ? processorOutL + processorOutR
				: rightPins == 0b01                     ? processorOutR
				: rightPins == 0b10                     ? processorOutL
														: busR;

			QCOMPARE(bus.left(0), expectedLeft);
			QCOMPARE(bus.right(0), expectedRight);
		}
	}

	void bufferPropertiesChangingUpdatesBuffers()
	{
		PluginAudioPorts<DynamicPlanar> ports{false};
		// Dynamic channel counts start out unset (0) rather than at a fixed value
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{0});
		QCOMPARE(ports.out().channelCount(), ch_cnt_t{0});

		// With dynamic channel counts, init() cannot size the buffers
		ports.init();
		QCOMPARE(ports.active(), false);

		ports.setChannelCounts(2, 2);

		// setChannelCounts() notifies the buffers through bufferPropertiesChanging()
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.out().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.active(), true);
		QCOMPARE(ports.buffers()->initialized(), true);
		QCOMPARE(ports.buffers()->frames(), Engine::audioEngine()->framesPerPeriod());

		auto input = ports.buffers()->input();
		auto output = ports.buffers()->output();
		QCOMPARE(input.channels(), ch_cnt_t{2});
		QCOMPARE(output.channels(), ch_cnt_t{2});
		QCOMPARE(input.frames(), Engine::audioEngine()->framesPerPeriod());
	}

	//! Cluster new-p14-405: a dynamic in-place processor that loses all of its inputs must see
	//! silence, not the block that was routed before. `send()` cleared its in-place buffer only
	//! after the zero-input guard, so the processor read the previous block's samples.
	void dynamicInplaceZeroInputClearsProcessorInput()
	{
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(frames > 0);

		PluginAudioPorts<DynamicInplacePlanar> ports{false};
		ports.setChannelCounts(2, 2);
		ports.init();
		QCOMPARE(ports.active(), true);
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.out().channelCount(), ch_cnt_t{2});

		// Track channel 0 (left) drives processor channel 0, track channel 1 (right) drives
		// processor channel 1.
		ports.in().setPin(0, 0, true);
		ports.in().setPin(1, 1, true);

		constexpr auto level = 0.5f;
		TestBus firstBus{frames};
		firstBus.setAll(level, level);

		std::array<float, 2> seen{-1.0f, -1.0f};
		auto router = ports.getRouter();
		const auto firstStatus = router.process(firstBus.audioBus(), [&](auto inOut) {
			seen[0] = inOut.sample(0, 0);
			seen[1] = inOut.sample(1, 0);
			return ProcessStatus::Continue;
		});
		QCOMPARE(firstStatus, ProcessStatus::Continue);
		QCOMPARE(seen[0], level);
		QCOMPARE(seen[1], level);

		// The processor loses both inputs but keeps its two outputs. The in-place buffer keeps its
		// size (max(0, 2) channels), so anything `send()` leaves there is what the processor reads.
		ports.setChannelCounts(0, 2);
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{0});
		QCOMPARE(ports.out().channelCount(), ch_cnt_t{2});

		TestBus secondBus{frames};
		secondBus.setAll(0.25f, -0.25f);

		ch_cnt_t seenChannels = 0;
		bool allSilent = true;
		const auto secondStatus = router.process(secondBus.audioBus(), [&](auto inOut) {
			seenChannels = inOut.channels();
			for (ch_cnt_t channel = 0; channel < inOut.channels(); ++channel)
			{
				for (f_cnt_t frame = 0; frame < inOut.frames(); ++frame)
				{
					if (inOut.sample(channel, frame) != 0.0f) { allSilent = false; }
				}
			}
			return ProcessStatus::Continue;
		});
		QCOMPARE(secondStatus, ProcessStatus::Continue);
		QCOMPARE(seenChannels, ch_cnt_t{2});
		QVERIFY(allSilent);
	}

	//! `PluginAudioPorts<MonoInplace>`/`<QuadInplace>` instantiate the statically
	//! in-place, non-interleaved buffer specialization. Only `channelName()` was
	//! exercised before; drive its buffer lifecycle as well.
	void planarInplaceBufferLifecycle()
	{
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(frames > 0);

		PluginAudioPorts<MonoInplace> mono{false};
		QVERIFY(mono.buffers() != nullptr);
		QCOMPARE(mono.buffers()->initialized(), false);
		QCOMPARE(mono.buffers()->frames(), f_cnt_t{0});
		QCOMPARE(mono.active(), false);

		mono.init();

		QCOMPARE(mono.active(), true);
		QCOMPARE(mono.buffers()->initialized(), true);
		QCOMPARE(mono.buffers()->frames(), frames);

		auto monoInOut = mono.buffers()->inputOutput();
		QCOMPARE(monoInOut.channels(), ch_cnt_t{1});
		QCOMPARE(monoInOut.frames(), frames);
		QVERIFY(monoInOut.bufferPtr(0) != nullptr);
		monoInOut.sample(0, 0) = 0.25f;
		QCOMPARE(monoInOut.sample(0, 0), 0.25f);

		// 4x4 in-place: each channel pointer must address its own writable
		// region of the buffer, laid out consecutively in one allocation
		PluginAudioPorts<QuadInplace> quad{false};
		quad.init();
		QCOMPARE(quad.active(), true);
		QCOMPARE(quad.buffers()->frames(), frames);

		auto quadInOut = quad.buffers()->inputOutput();
		QCOMPARE(quadInOut.channels(), ch_cnt_t{4});
		QCOMPARE(quadInOut.frames(), frames);
		for (ch_cnt_t channel = 0; channel < 4; ++channel)
		{
			quadInOut.sample(channel, 0) = static_cast<float>(channel) + 1.0f;
		}
		for (ch_cnt_t channel = 0; channel < 4; ++channel)
		{
			QCOMPARE(quadInOut.sample(channel, 0), static_cast<float>(channel) + 1.0f);
		}
		QCOMPARE(quadInOut.bufferPtr(1) - quadInOut.bufferPtr(0), frames);
		QCOMPARE(quadInOut.bufferPtr(2) - quadInOut.bufferPtr(1), frames);
		QCOMPARE(quadInOut.bufferPtr(3) - quadInOut.bufferPtr(2), frames);
	}

	//! The shared helper must preserve combined channel totals wider than ch_cnt_t.
	void checkedSizeHelperAcceptsWideChannelTotal()
	{
		// The helper must accept a combined channel total wider than ch_cnt_t.
		QCOMPARE(detail::checkedSizeFromCounts(std::size_t{80000}, f_cnt_t{1}), std::size_t{80000});
	}

	//! Every plugin storage variant rejects overflowing products without mutation.
	void oversizedBufferRequestIsRejectedWithoutMutation()
	{
		// frames = (SIZE_MAX/4)+1 with 4 channels wraps a 64-bit product to a
		// small value; pre-fix this allocates a tiny vector yet reports huge frames.
		constexpr f_cnt_t hugeFrames = static_cast<f_cnt_t>(std::numeric_limits<std::size_t>::max() / 2) + 1;

		// Dynamic planar (non-interleaved, non-inplace): channelsIn+channelsOut * frames
		PluginAudioPorts<DynamicPlanar> planar{false};
		planar.buffers()->updateBuffers(2, 2, hugeFrames);
		QCOMPARE(planar.buffers()->initialized(), false);
		QCOMPARE(planar.buffers()->frames(), f_cnt_t{0});

		// Statically in-place planar: max(channelsIn, channelsOut) * frames
		PluginAudioPorts<QuadInplace> inplace{false};
		inplace.init();
		const auto goodFrames = Engine::audioEngine()->framesPerPeriod();
		QCOMPARE(inplace.buffers()->frames(), goodFrames);
		auto* goodPtr = inplace.buffers()->inputOutput().bufferPtr(0);
		inplace.buffers()->updateBuffers(4, 4, hugeFrames);
		// Existing buffer remains valid and unchanged
		QCOMPARE(inplace.buffers()->frames(), goodFrames);
		QCOMPARE(inplace.buffers()->inputOutput().bufferPtr(0), goodPtr);
		QCOMPARE(inplace.buffers()->initialized(), true);

		// Interleaved in-place: frames * channels
		InterleavedStereoPorts inter{false};
		inter.buffers()->updateBuffers(2, 2, hugeFrames);
		QCOMPARE(inter.buffers()->initialized(), false);
		QCOMPARE(inter.buffers()->frames(), f_cnt_t{0});
	}

	void portsWithoutBuffersAreInactive()
	{
		NullBufferPorts<InterleavedStereo> ports{false};
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.buffers(), nullptr);
		QCOMPARE(ports.active(), false);

		const NullBufferPorts<InterleavedStereo>& constPorts = ports;
		QCOMPARE(constPorts.constBuffers(), nullptr);
		QCOMPARE(constPorts.active(), false);
	}

	//! new-p10-490: a project file cannot give a processor whose port counts are fixed at
	//! compile time counts its buffers and router cannot represent. `loadSettings()` used to
	//! accept any count up to `MaxChannelsPerAudioBuffer`, so this interleaved 2x2 processor
	//! reported 4 in / 4 out while its only route is the two-channel one (`send()` and
	//! `receive()` assert `channelCount() == 2`, which a release build compiles out). The
	//! block is refused as a whole, exactly like a count above the engine's own limit, and
	//! the processor keeps the counts its buffers were built for.
	void projectFileCannotChangeFixedPortCounts()
	{
		InterleavedStereoPorts ports{false};
		ports.init();
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.out().channelCount(), ch_cnt_t{2});

		QVERIFY(loadPins(ports, 4, 4));

		QVERIFY2(ports.in().channelCount() == ch_cnt_t{2},
			"a project file gave the fixed 2-in processor more than two inputs");
		QVERIFY2(ports.out().channelCount() == ch_cnt_t{2},
			"a project file gave the fixed 2-out processor more than two outputs");
		// The refused block did not half-apply: the default stereo diagonal is untouched.
		QVERIFY(ports.in().enabled(0, 0));
		QVERIFY(ports.in().enabled(1, 1));
		QVERIFY(!ports.in().enabled(0, 1));
		QVERIFY(ports.out().enabled(0, 0));
		QVERIFY(ports.out().enabled(1, 1));
		QVERIFY(!ports.out().enabled(1, 0));
	}

	//! ... and a count that is legal elsewhere but contradicts the settings is refused too:
	//! a 0-in/2-out instrument file loaded into this 2-in processor would leave `send()` with
	//! nothing to write while the processor's process method still reads two input channels.
	void projectFileCannotDropAFixedPortSide()
	{
		InterleavedStereoPorts ports{false};
		QVERIFY(loadPins(ports, 0, 2));
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.out().channelCount(), ch_cnt_t{2});
		QVERIFY(ports.in().enabled(1, 1));
	}

	//! A planar 4x4 processor keeps its four channels: its buffer has exactly 4 + 4 access
	//! buffer slots (see the static_assert above), so wider counts from a file have nowhere
	//! to land, and narrower ones would leave channels the processor still renders unowned.
	void projectFileCannotResizeAPlanarFixedProcessor()
	{
		PluginAudioPorts<QuadInplace> quad{false};
		quad.init();
		QCOMPARE(quad.in().channelCount(), ch_cnt_t{4});

		QVERIFY(loadPins(quad, 6, 2));

		QCOMPARE(quad.in().channelCount(), ch_cnt_t{4});
		QCOMPARE(quad.out().channelCount(), ch_cnt_t{4});
		QVERIFY(quad.in().enabled(0, 0));
		QVERIFY(quad.in().enabled(1, 1));
	}

	//! The check follows the processor's own settings, not a blanket limit: a processor with
	//! dynamic counts loads the file's counts, the widest a buffer holds included.
	void dynamicPortsStillTakeTheFilesCounts()
	{
		PluginAudioPorts<DynamicPlanar> ports{false};
		QVERIFY(loadPins(ports, MaxChannelsPerAudioBuffer, 2));
		QCOMPARE(ports.in().channelCount(), MaxChannelsPerAudioBuffer);
		QCOMPARE(ports.out().channelCount(), ch_cnt_t{2});
		QVERIFY(ports.in().enabled(0, 0));
		QVERIFY(ports.in().enabled(0, 1));
	}

	//! The processor's own file still loads, pins and all: only counts that contradict the
	//! compile-time settings are refused.
	void projectFileCountsThatMatchTheFixedPortsStillLoad()
	{
		InterleavedStereoPorts ports{false};
		QVERIFY(loadPins(ports, 2, 2));
		QCOMPARE(ports.in().channelCount(), ch_cnt_t{2});
		QVERIFY(ports.in().enabled(0, 0));
		QVERIFY(ports.in().enabled(0, 1));
		QVERIFY(!ports.in().enabled(1, 1));
		QVERIFY(ports.out().enabled(1, 0));
		QVERIFY(!ports.out().enabled(0, 0));
	}

	//! A refused load leaves a processor the render path can still run: an identity stereo
	//! processor passes the bus through unchanged, with the model and the buffers agreeing
	//! on two channels.
	void refusedCountsLeaveTheRouterUsable()
	{
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(frames > 0);

		InterleavedStereoPorts ports{false};
		ports.init();
		QVERIFY(loadPins(ports, 4, 4));
		QCOMPARE(ports.buffers()->inputOutput().frames(), frames);

		TestBus bus{frames};
		bus.setAll(0.5f, -0.25f);
		auto router = ports.getRouter();
		const auto status = router.process(bus.audioBus(), [](auto) { return ProcessStatus::Continue; });
		QCOMPARE(status, ProcessStatus::Continue);
		QCOMPARE(bus.left(0), 0.5f);
		QCOMPARE(bus.right(0), -0.25f);
	}
};

QTEST_GUILESS_MAIN(PluginAudioPortsTest)
#include "PluginAudioPortsTest.moc"
