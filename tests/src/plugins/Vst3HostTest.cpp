/*
 * Vst3HostTest.cpp - integration tests for the in-process VST3 host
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

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cmath>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include "../core/AllocationProbe.h"
#include "Midi.h"
#include "PluginWindowSystem.h"
#include "Vst3ComponentHandler.h"
#include "Vst3EditorSession.h"
#include "Vst3Host.h"
#include "Vst3MidiEvent.h"
#include "Vst3MidiMapping.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"

#ifndef VST3_TEST_PLUGIN_PATH
#define VST3_TEST_PLUGIN_PATH ""
#endif

namespace lmms::vst3
{

struct MidiQueueTestAccess
{
	// Seed an empty ring while it has no producers or consumer. Each slot is
	// free for the first position at or after start that maps to it.
	static void seedEmpty(MidiQueue& queue, std::uint32_t start)
	{
		queue.m_enqueue.store(start, std::memory_order_relaxed);
		queue.m_dequeue.store(start, std::memory_order_relaxed);
		for (std::uint32_t i = 0; i < kMidiQueueCapacity; ++i)
		{
			const std::uint32_t position = start + i;
			queue.m_cells[position & MidiQueue::kMask].sequence.store(position, std::memory_order_relaxed);
		}
	}
};

namespace
{
constexpr double TestSampleRate = 48000.0;
constexpr int TestBlockSize = 512;
constexpr int TestFrames = 256;
constexpr std::uint32_t MidiCounterSignBoundary = 0x80000000u;
constexpr auto MidiCounterLastPosition = std::numeric_limits<std::uint32_t>::max();

//! Plug-in under test: the SDK's "again-sample-accurate" example, a
//! sample-accurate gain plug-in. It has two parameters: a stepped bypass
//! switch (id 0) and a continuous gain (id 1) whose normalized value is the
//! linear gain factor, which makes it easy to assert exact sample values.
constexpr const char* TestPluginClass = "AGain Sample Accurate";
constexpr std::uint32_t BypassParamId = 0;
constexpr std::uint32_t GainParamId = 1;

auto rms(const std::vector<float>& data) -> double
{
	double sum = 0.0;
	for (const auto value : data)
	{
		sum += static_cast<double>(value) * static_cast<double>(value);
	}
	return data.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(data.size()));
}
//! An edit controller whose IMidiMapping maps CC74 on channel 3 to parameter 74 and channel
//! pressure on channel 3 to parameter 128 - the two MPE axes on one member channel.
class MappingController : public Steinberg::Vst::IEditController, public Steinberg::Vst::IMidiMapping
{
public:
	virtual ~MappingController() = default;
	Steinberg::tresult PLUGIN_API getMidiControllerAssignment(Steinberg::int32, Steinberg::int16 channel,
		Steinberg::Vst::CtrlNumber number, Steinberg::Vst::ParamID& id) override
	{
		if (channel != 3 || (number != 74 && number != Steinberg::Vst::kAfterTouch)) { return Steinberg::kResultFalse; }
		id = static_cast<Steinberg::Vst::ParamID>(number);
		return Steinberg::kResultTrue;
	}
	Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID iid, void** obj) override
	{
		if (Steinberg::FUnknownPrivate::iidEqual(iid, Steinberg::Vst::IMidiMapping::iid))
		{
			*obj = static_cast<Steinberg::Vst::IMidiMapping*>(this);
			return Steinberg::kResultOk;
		}
		*obj = nullptr;
		return Steinberg::kNoInterface;
	}
	Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
	Steinberg::uint32 PLUGIN_API release() override { return 1; }
	Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown*) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API terminate() override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream*) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream*) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream*) override { return Steinberg::kResultOk; }
	Steinberg::int32 PLUGIN_API getParameterCount() override { return 0; }
	Steinberg::tresult PLUGIN_API getParameterInfo(Steinberg::int32, Steinberg::Vst::ParameterInfo&) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API getParamStringByValue(Steinberg::Vst::ParamID, Steinberg::Vst::ParamValue, Steinberg::Vst::String128) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API getParamValueByString(Steinberg::Vst::ParamID, Steinberg::Vst::TChar*, Steinberg::Vst::ParamValue&) override { return Steinberg::kResultFalse; }
	Steinberg::Vst::ParamValue PLUGIN_API normalizedParamToPlain(Steinberg::Vst::ParamID, Steinberg::Vst::ParamValue v) override { return v; }
	Steinberg::Vst::ParamValue PLUGIN_API plainParamToNormalized(Steinberg::Vst::ParamID, Steinberg::Vst::ParamValue v) override { return v; }
	Steinberg::Vst::ParamValue PLUGIN_API getParamNormalized(Steinberg::Vst::ParamID) override { return 0.0; }
	Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID, Steinberg::Vst::ParamValue) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API setComponentHandler(Steinberg::Vst::IComponentHandler*) override { return Steinberg::kResultOk; }
	Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString) override { return nullptr; }
};

//! A second controller assignment for the same parameter, as IMidiMapping permits.
class AliasedMappingController : public MappingController
{
public:
	Steinberg::tresult PLUGIN_API getMidiControllerAssignment(Steinberg::int32 busIndex,
		Steinberg::int16 channel, Steinberg::Vst::CtrlNumber number, Steinberg::Vst::ParamID& id) override
	{
		if (channel == 3 && number == 75)
		{
			id = 74;
			return Steinberg::kResultTrue;
		}
		return MappingController::getMidiControllerAssignment(busIndex, channel, number, id);
	}
};

//! A stand-in editor view that keeps the frame the host gives it, so a case can question that frame
//! the way a faulty editor would. The case owns it, not the session: its reference count is fixed.
class FrameProbeView : public Steinberg::IPlugView
{
public:
	Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID iid, void** obj) override
	{
		if (Steinberg::FUnknownPrivate::iidEqual(iid, Steinberg::IPlugView::iid)
			|| Steinberg::FUnknownPrivate::iidEqual(iid, Steinberg::FUnknown::iid))
		{
			*obj = static_cast<Steinberg::IPlugView*>(this);
			return Steinberg::kResultOk;
		}
		*obj = nullptr;
		return Steinberg::kNoInterface;
	}
	Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
	Steinberg::uint32 PLUGIN_API release() override { return 1; }
	Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString) override { return Steinberg::kResultTrue; }
	Steinberg::tresult PLUGIN_API attached(void*, Steinberg::FIDString) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API removed() override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API onWheel(float) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API onKeyDown(Steinberg::char16, Steinberg::int16, Steinberg::int16) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API onKeyUp(Steinberg::char16, Steinberg::int16, Steinberg::int16) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API getSize(Steinberg::ViewRect*) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect*) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API onFocus(Steinberg::TBool) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API setFrame(Steinberg::IPlugFrame* frame) override { m_frame = frame; return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API canResize() override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect*) override { return Steinberg::kResultFalse; }

	//! The frame the last setFrame() gave this view; the session clears it when the editor closes.
	Steinberg::IPlugFrame* frame() const { return m_frame; }

private:
	Steinberg::IPlugFrame* m_frame = nullptr;
};

//! A controller whose editor is the probe view: the session asks the controller for it.
class FrameProbeController : public MappingController
{
public:
	Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString) override { return &m_view; }

	FrameProbeView m_view;
};

//! A stand-in timer handler: it counts the onTimer() calls the run loop delivers to it.
class TimerProbeHandler : public Steinberg::Linux::ITimerHandler
{
public:
	Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void** obj) override
	{
		if (obj != nullptr) { *obj = nullptr; }
		return Steinberg::kNoInterface;
	}
	Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
	Steinberg::uint32 PLUGIN_API release() override { return 1; }
	void PLUGIN_API onTimer() override { ++ticks; }

	int ticks = 0;
};

//! The queue @a changes holds for parameter @a id, or nullptr.
auto queueFor(Steinberg::Vst::IParameterChanges& changes, Steinberg::Vst::ParamID id) -> Steinberg::Vst::IParamValueQueue*
{
	for (Steinberg::int32 i = 0; i < changes.getParameterCount(); ++i)
	{
		auto* queue = changes.getParameterData(i);
		if (queue != nullptr && queue->getParameterId() == id) { return queue; }
	}
	return nullptr;
}

//! Point @a index of @a queue as (sample offset, value); (-1, -1) when there is none.
auto pointOf(Steinberg::Vst::IParamValueQueue* queue, Steinberg::int32 index) -> std::pair<Steinberg::int32, double>
{
	Steinberg::int32 offset = -1;
	Steinberg::Vst::ParamValue value = -1.0;
	if (queue == nullptr || queue->getPoint(index, offset, value) != Steinberg::kResultTrue) { return {-1, -1.0}; }
	return {offset, value};
}

auto addPointTo(Steinberg::Vst::ParameterChanges& changes, Steinberg::Vst::ParamID id, Steinberg::int32 offset, double value)
{
	Steinberg::int32 index = 0;
	changes.addParameterData(id, index)->addPoint(offset, value, index);
}

//! Drains everything the queue holds and @returns how many events arrived at @a frame, or -1 when
//! one of them arrived somewhere else (a rebase moves it).
auto drainAllAtFrame(MidiQueue& queue, std::vector<MidiEventIn>& scratch, Steinberg::int32 frame) -> int
{
	Steinberg::Vst::EventList list{kMaxMidiEventsPerBlock};
	const int taken = drainMidiIntoEventList(queue, scratch, list, 0, TestFrames);
	for (int i = 0; i < taken; ++i)
	{
		Steinberg::Vst::Event event{};
		if (list.getEvent(i, event) != Steinberg::kResultOk || event.sampleOffset != frame) { return -1; }
	}
	return taken;
}

//! Pushes @a count events at @a frame, drains them, and @returns how many arrived at that frame
//! (-1 when one arrived elsewhere), so a block that carries nothing is one assertion.
auto pushAndDrainAtFrame(MidiQueue& queue, std::vector<MidiEventIn>& scratch, int count,
	Steinberg::int32 frame) -> int
{
	for (int i = 0; i < count; ++i)
	{
		if (!queue.push({static_cast<std::uint8_t>(MidiNoteOn), 0, 60, 100, frame})) { return -1; }
	}
	return drainAllAtFrame(queue, scratch, frame);
}

} // namespace

class Vst3HostTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void testIdentity();
	void testParameters();
	void testParameterSetGet();
	void testStateRoundTrip();
	void testAudioGain();
	void testAudioSilenceWhenGainIsZero();
	void testChannelPartition();
	void testNullChannelPointersReadSilenceAndWriteScratch();
	void testMidiControllersReachMappedParameters();
	void testMappedControllersKeepTheirFrame();
	void testParameterChangesAreSlicedPerChunk();
	void testAFullParameterQueueKeepsTheNewestValue();
	void testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart();
	void testMidiCarryIsConsumedExactlyOverManyQueuePositions();
	void testMidiFreshOffsetAfterConsumedCarryAndHalfCycle();
	void testMidiUnmarkedQueueKeepsFreshOffsetsAtCounterBoundaries();
	void testMidiCarryAcrossCounterWrap();
	void testMidiEmptyAtCounterSignBoundary();
	void testMidiFullAtCounterSignBoundary();
	void testAliasedControllersKeepNewestDeferredPoint();
	void testRebuildingControllerMapClearsDeferredPoints();
	void testPrepareRejectsInvalidRequests();
	void testComponentHandlerAnswersInterfaceQueries();
	void testEditorFrameRefusesANullOutPointer();
	void testEditorTimerPeriodPastQtsSignedIntervalIsRefused();
	void testNonFiniteParameterValuesAreRefused();
	void testReprepareGateQuiescesAllActiveAudioCalls();
	void testDroppedOutputCounterUsesAtomicAccess();
	void testDroppedMidiCounterUsesAtomicAccess();
	void testRetriggerGetsANewNoteId();
	void testNonFiniteNoteExpressionIsNotCarried();
	void testEditorRefusalWithoutAnErrorStringDoesNotCrash();

private:
	void process(HostedPlugin& plugin, const std::vector<std::vector<float>>& inputs,
		std::vector<std::vector<float>>& outputs, int frames);

	HostedPlugin m_plugin;
};

void Vst3HostTest::initTestCase()
{
	const QString path = QStringLiteral(VST3_TEST_PLUGIN_PATH);
	if (path.isEmpty() || !QFileInfo::exists(path))
	{
		QSKIP("no VST3 test plug-in available (build the SDK's 'again-sample-accurate' "
			"sample and configure with -DLMMS_VST3_TEST_PLUGIN=<bundle>)");
	}
	QString error;
	QVERIFY2(m_plugin.load(path, QString::fromLatin1(TestPluginClass), &error), qPrintable(error));
	QVERIFY(m_plugin.isLoaded());
	QString prepareError;
	QVERIFY2(m_plugin.prepare(TestSampleRate, TestBlockSize, &prepareError), qPrintable(prepareError));
}

void Vst3HostTest::testIdentity()
{
	QCOMPARE(m_plugin.className(), QString::fromLatin1(TestPluginClass));
	QVERIFY(m_plugin.vendor().contains(QStringLiteral("Steinberg")));
	QCOMPARE(m_plugin.isInstrument(), false);

	const auto& layout = m_plugin.busLayout();
	QCOMPARE(layout.inputs, 2);
	QCOMPARE(layout.outputs, 2);
	QCOMPARE(layout.hasSideChain, false);
	QCOMPARE(layout.inputBusChannels.size(), std::size_t{1});
	QCOMPARE(layout.outputBusChannels.size(), std::size_t{1});
}

void Vst3HostTest::testParameters()
{
	const auto& parameters = m_plugin.parameters();
	QVERIFY(parameters.size() >= 2);

	// parameters are ordered by id: 0 = Bypass (stepped switch, no unit),
	// 1 = Gain (continuous, normalized == linear gain, displayed in percent)
	QCOMPARE(parameters[0].id, BypassParamId);
	QCOMPARE(parameters[0].title, QStringLiteral("Bypass"));
	QCOMPARE(parameters[0].stepped, true);
	QCOMPARE(parameters[0].bypass, true);

	QCOMPARE(parameters[1].id, GainParamId);
	QCOMPARE(parameters[1].title, QStringLiteral("Gain"));
	QCOMPARE(parameters[1].units, QStringLiteral("%"));
	QCOMPARE(parameters[1].stepped, false);
	QCOMPARE(parameters[1].bypass, false);
	QVERIFY(std::abs(parameters[1].defaultNormalized - 1.0f) < 1e-6f);

	// ids must be unique and indexable without allocation
	for (std::size_t i = 0; i < parameters.size(); ++i)
	{
		QCOMPARE(m_plugin.paramIndex(parameters[i].id), static_cast<int>(i));
	}
	QCOMPARE(m_plugin.paramIndex(0xdeadbeefu), -1);
}

void Vst3HostTest::testParameterSetGet()
{
	m_plugin.setParamNormalized(GainParamId, 0.25f);
	QCOMPARE(m_plugin.paramNormalized(GainParamId), 0.25f);

	// out of range values are clamped, not wrapped
	m_plugin.setParamNormalized(GainParamId, 2.0f);
	QCOMPARE(m_plugin.paramNormalized(GainParamId), 1.0f);
	m_plugin.setParamNormalized(GainParamId, -1.0f);
	QCOMPARE(m_plugin.paramNormalized(GainParamId), 0.0f);

	// unknown ids are ignored
	m_plugin.setParamNormalized(0xdeadbeefu, 0.5f);
	QCOMPARE(m_plugin.paramNormalized(0xdeadbeefu), 0.0f);
}

void Vst3HostTest::testStateRoundTrip()
{
	const auto& layout = m_plugin.busLayout();
	std::vector<std::vector<float>> inputs(layout.inputs, std::vector<float>(TestFrames, 0.5f));
	std::vector<std::vector<float>> outputs(layout.outputs, std::vector<float>(TestFrames, 0.0f));

	m_plugin.setParamNormalized(GainParamId, 0.3f);
	// Parameter changes reach the processor through process(); a host saves the
	// plug-in state after the value has been delivered.
	process(m_plugin, inputs, outputs, TestFrames);

	QByteArray componentState;
	QByteArray controllerState;
	QVERIFY(m_plugin.saveState(&componentState, &controllerState));
	QVERIFY(!componentState.isEmpty());

	m_plugin.setParamNormalized(GainParamId, 0.9f);
	QCOMPARE(m_plugin.paramNormalized(GainParamId), 0.9f);
	process(m_plugin, inputs, outputs, TestFrames);
	QVERIFY2(std::abs(rms(outputs[0]) - 0.45) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));

	QVERIFY(m_plugin.loadState(componentState, controllerState));
	QVERIFY(std::abs(m_plugin.paramNormalized(GainParamId) - 0.3f) < 1e-6f);

	// the restored state must reach the processor, not just the controller
	std::fill(outputs[0].begin(), outputs[0].end(), 0.0f);
	std::fill(outputs[1].begin(), outputs[1].end(), 0.0f);
	process(m_plugin, inputs, outputs, TestFrames);
	QVERIFY2(std::abs(rms(outputs[0]) - 0.15) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));
}

void Vst3HostTest::testAudioGain()
{
	const auto& layout = m_plugin.busLayout();
	std::vector<std::vector<float>> inputs(layout.inputs, std::vector<float>(TestFrames, 0.5f));
	std::vector<std::vector<float>> outputs(layout.outputs, std::vector<float>(TestFrames, 0.0f));

	// the normalized gain value is the linear gain factor
	m_plugin.setParamNormalized(GainParamId, 0.5f);
	process(m_plugin, inputs, outputs, TestFrames);
	QVERIFY2(std::abs(rms(outputs[0]) - 0.25) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));
	QVERIFY2(std::abs(rms(outputs[1]) - 0.25) < 1e-6, qPrintable(QString::number(rms(outputs[1]))));

	std::fill(outputs[0].begin(), outputs[0].end(), 0.0f);
	std::fill(outputs[1].begin(), outputs[1].end(), 0.0f);
	m_plugin.setParamNormalized(GainParamId, 1.0f);
	process(m_plugin, inputs, outputs, TestFrames);
	QVERIFY2(std::abs(rms(outputs[0]) - 0.5) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));
}

void Vst3HostTest::testAudioSilenceWhenGainIsZero()
{
	const auto& layout = m_plugin.busLayout();
	std::vector<std::vector<float>> inputs(layout.inputs, std::vector<float>(TestFrames, 0.5f));
	std::vector<std::vector<float>> outputs(layout.outputs, std::vector<float>(TestFrames, 0.0f));

	m_plugin.setParamNormalized(GainParamId, 0.0f);
	process(m_plugin, inputs, outputs, TestFrames);
	QCOMPARE(rms(outputs[0]), 0.0);
	QCOMPARE(rms(outputs[1]), 0.0);
}

void Vst3HostTest::testChannelPartition()
{
	const auto& layout = m_plugin.busLayout();
	std::vector<std::vector<float>> inputs(layout.inputs, std::vector<float>(TestFrames, 0.0f));
	std::vector<std::vector<float>> outputs(layout.outputs, std::vector<float>(TestFrames, 0.0f));
	std::fill(inputs[0].begin(), inputs[0].end(), 0.5f);
	std::fill(inputs[1].begin(), inputs[1].end(), 0.25f);

	m_plugin.setParamNormalized(GainParamId, 1.0f);
	process(m_plugin, inputs, outputs, TestFrames);
	QVERIFY(std::abs(rms(outputs[0]) - 0.5) < 1e-6);
	QVERIFY(std::abs(rms(outputs[1]) - 0.25) < 1e-6);
}

/*! luna patrol BUG 7 (cluster new-p16-262): a caller may hand the host a null channel array, or a
 *  null entry beside a valid channel, with a positive channel count. The bus mapping must treat a
 *  channel it was not given as absent - null inputs read the host's silence buffer, null outputs
 *  write the host's scratch buffer - and never dereference null. The fixture is re-prepared here
 *  so the check starts from a known layout; an ordinary stereo call is the positive control, so a
 *  mapping that refused every request would fail it. */
void Vst3HostTest::testNullChannelPointersReadSilenceAndWriteScratch()
{
	QString error;
	QVERIFY2(m_plugin.prepare(TestSampleRate, TestBlockSize, &error), qPrintable(error));
	QVERIFY(m_plugin.isPrepared());
	m_plugin.setParamNormalized(GainParamId, 1.0f);

	const auto& layout = m_plugin.busLayout();
	QCOMPARE(layout.inputs, 2);
	QCOMPARE(layout.outputs, 2);

	std::vector<std::vector<float>> inputs(layout.inputs, std::vector<float>(TestFrames, 0.5f));
	std::vector<std::vector<float>> outputs(layout.outputs, std::vector<float>(TestFrames, 0.0f));
	std::vector<const float*> inputPointers{inputs[0].data(), inputs[1].data()};
	std::vector<float*> outputPointers{outputs[0].data(), outputs[1].data()};

	// positive control: the ordinary stereo call passes audio through at gain 1.
	m_plugin.process(inputPointers.data(), outputPointers.data(), 2, 2, TestFrames);
	QVERIFY2(std::abs(rms(outputs[0]) - 0.5) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));
	QVERIFY2(std::abs(rms(outputs[1]) - 0.5) < 1e-6, qPrintable(QString::number(rms(outputs[1]))));

	// 1. a null input array with a positive count: every channel reads silence.
	std::fill(outputs[0].begin(), outputs[0].end(), 0.0f);
	std::fill(outputs[1].begin(), outputs[1].end(), 0.0f);
	m_plugin.process(nullptr, outputPointers.data(), 2, 2, TestFrames);
	QCOMPARE(rms(outputs[0]), 0.0);
	QCOMPARE(rms(outputs[1]), 0.0);

	// 2. one null input entry beside a valid channel: that channel is silent, the other is not.
	std::fill(outputs[0].begin(), outputs[0].end(), 0.0f);
	std::fill(outputs[1].begin(), outputs[1].end(), 0.0f);
	inputPointers[1] = nullptr;
	m_plugin.process(inputPointers.data(), outputPointers.data(), 2, 2, TestFrames);
	inputPointers[1] = inputs[1].data();
	QVERIFY2(std::abs(rms(outputs[0]) - 0.5) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));
	QCOMPARE(rms(outputs[1]), 0.0);

	// 3. a null output array: the plug-in renders into the host's scratch buffer, so the request
	//    completes, the caller's buffers are left untouched, and the next call still works.
	std::fill(outputs[0].begin(), outputs[0].end(), 0.0f);
	std::fill(outputs[1].begin(), outputs[1].end(), 0.0f);
	m_plugin.process(inputPointers.data(), nullptr, 2, 2, TestFrames);
	QCOMPARE(rms(outputs[0]), 0.0);
	QCOMPARE(rms(outputs[1]), 0.0);
	m_plugin.process(inputPointers.data(), outputPointers.data(), 2, 2, TestFrames);
	QVERIFY2(std::abs(rms(outputs[0]) - 0.5) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));

	// 4. one null output entry: the channel that was provided still receives its audio.
	std::fill(outputs[0].begin(), outputs[0].end(), 0.0f);
	outputPointers[1] = nullptr;
	m_plugin.process(inputPointers.data(), outputPointers.data(), 2, 2, TestFrames);
	outputPointers[1] = outputs[1].data();
	QVERIFY2(std::abs(rms(outputs[0]) - 0.5) < 1e-6, qPrintable(QString::number(rms(outputs[0]))));

	// 5. a request longer than the prepared block, with a null output entry: the chunked path
	//    points into the same fallbacks and the provided channel is rendered whole.
	constexpr int LongFrames = TestBlockSize + 128;
	std::vector<std::vector<float>> longInputs(layout.inputs, std::vector<float>(LongFrames, 0.5f));
	std::vector<std::vector<float>> longOutputs(layout.outputs, std::vector<float>(LongFrames, 0.0f));
	std::vector<const float*> longInputPointers{longInputs[0].data(), longInputs[1].data()};
	std::vector<float*> longOutputPointers{longOutputs[0].data(), nullptr};
	m_plugin.process(longInputPointers.data(), longOutputPointers.data(), 2, 2, LongFrames);
	QVERIFY2(std::abs(rms(longOutputs[0]) - 0.5) < 1e-6, qPrintable(QString::number(rms(longOutputs[0]))));
	QCOMPARE(rms(longOutputs[1]), 0.0);
}

void Vst3HostTest::process(HostedPlugin& plugin, const std::vector<std::vector<float>>& inputs,
	std::vector<std::vector<float>>& outputs, int frames)
{
	std::vector<const float*> inputPointers;
	inputPointers.reserve(inputs.size());
	for (const auto& channel : inputs) { inputPointers.push_back(channel.data()); }

	std::vector<float*> outputPointers;
	outputPointers.reserve(outputs.size());
	for (auto& channel : outputs) { outputPointers.push_back(channel.data()); }

	plugin.process(inputPointers.data(), outputPointers.data(),
		static_cast<int>(inputPointers.size()), static_cast<int>(outputPointers.size()), frames);
}

} // namespace lmms::vst3

namespace lmms::vst3
{

/*! Engine audit E10: an MPE member channel's timbre (CC74) and pressure become parameter changes
 *  for the parameters the plug-in's IMidiMapping names; an unmapped controller is left alone. */
void Vst3HostTest::testMidiControllersReachMappedParameters()
{
	MappingController controller;
	MidiControllerMap map;
	map.build(&controller, 0);
	QCOMPARE(map.mappedCount(), 2);
	Steinberg::Vst::ParameterChanges changes(4);
	MidiEventIn timbre{static_cast<std::uint8_t>(MidiControlChange), 3, 74, 127, 0};
	MidiEventIn pressure{static_cast<std::uint8_t>(MidiChannelPressure), 3, 64, 0, 0};
	MidiEventIn elsewhere{static_cast<std::uint8_t>(MidiControlChange), 2, 74, 127, 0};
	QVERIFY(map.apply(timbre, &changes));
	QVERIFY(map.apply(pressure, &changes));
	QVERIFY(!map.apply(elsewhere, &changes));
	QCOMPARE(changes.getParameterCount(), 2);
	Steinberg::int32 offset = 0;
	Steinberg::Vst::ParamValue value = 0.0;
	changes.getParameterData(0)->getPoint(0, offset, value);
	QCOMPARE(changes.getParameterData(0)->getParameterId(), Steinberg::Vst::ParamID{74});
	QCOMPARE(value, 1.0);
	changes.getParameterData(1)->getPoint(0, offset, value);
	QCOMPARE(changes.getParameterData(1)->getParameterId(), Steinberg::Vst::ParamID{Steinberg::Vst::kAfterTouch});
	QVERIFY(std::abs(value - 64.0 / 127.0) < 1e-9);
}

/*! 0.5.0 W4 (review lane20 luna BUG 4): a mapped controller, channel pressure and pitch bend
 *  reach the plug-in's parameter queue at their own frame, not at the request's first frame; a
 *  frame past the request is bounded to its last frame (a point must lie inside the block), and
 *  the mapped controllers are not sent as events too. */
void Vst3HostTest::testMappedControllersKeepTheirFrame()
{
	MappingController controller;
	MidiControllerMap map;
	map.build(&controller, 0);
	constexpr int Frames = 1024;
	auto queue = std::make_unique<MidiQueue>();
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiChannelPressure), 3, 32, 0, 700}));
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiControlChange), 3, 74, 127, 300}));
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiControlChange), 3, 74, 0, Frames + 50}));
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	Steinberg::Vst::EventList events{kMaxMidiEventsPerBlock};
	Steinberg::Vst::ParameterChanges changes(4);
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, events, 0, Frames, &map, &changes), 3);
	QCOMPARE(events.getEventCount(), 0);
	auto* timbre = queueFor(changes, 74);
	QVERIFY(timbre != nullptr);
	QCOMPARE(timbre->getPointCount(), 2);
	QCOMPARE(pointOf(timbre, 0), std::make_pair(Steinberg::int32{300}, 1.0));
	QCOMPARE(pointOf(timbre, 1), std::make_pair(Steinberg::int32{Frames - 1}, 0.0));
	auto* pressure = queueFor(changes, Steinberg::Vst::kAfterTouch);
	QVERIFY(pressure != nullptr);
	QCOMPARE(pointOf(pressure, 0).first, Steinberg::int32{700});
	QVERIFY(std::abs(pointOf(pressure, 0).second - 32.0 / 127.0) < 1e-9);
}

/*! 0.5.0 W4: a request longer than the prepared block is processed in chunks, and each chunk gets
 *  only the points that fall in it, rebased to its start - so no point lands past numSamples and
 *  none is delivered twice. A parameter with no point in a chunk is not in that chunk's list. */
void Vst3HostTest::testParameterChangesAreSlicedPerChunk()
{
	Steinberg::Vst::ParameterChanges request(4);
	addPointTo(request, 1, 0, 0.25);    // a host change: the start of the request
	addPointTo(request, 1, 600, 0.75);  // a mapped controller in the second chunk
	addPointTo(request, 2, 511, 0.5);   // the last frame of the first chunk
	Steinberg::Vst::ParameterChanges chunk(4);
	sliceParameterChanges(request, chunk, 0, 512);
	QCOMPARE(chunk.getParameterCount(), 2);
	QCOMPARE(queueFor(chunk, 1)->getPointCount(), 1);
	QCOMPARE(pointOf(queueFor(chunk, 1), 0), std::make_pair(Steinberg::int32{0}, 0.25));
	QCOMPARE(pointOf(queueFor(chunk, 2), 0), std::make_pair(Steinberg::int32{511}, 0.5));
	chunk.clearQueue();
	sliceParameterChanges(request, chunk, 512, 512);
	QCOMPARE(chunk.getParameterCount(), 1);
	QVERIFY(queueFor(chunk, 2) == nullptr);
	QCOMPARE(queueFor(chunk, 1)->getPointCount(), 1);
	QCOMPARE(pointOf(queueFor(chunk, 1), 0), std::make_pair(Steinberg::int32{600 - 512}, 0.75));
	chunk.clearQueue();
	sliceParameterChanges(request, chunk, 1024, 37);  // the tail chunk holds nothing
	QCOMPARE(chunk.getParameterCount(), 0);
}

/*! 0.5.0 W4: a burst of controller points never grows a parameter's queue past the points the SDK
 *  reserves (no allocation on the audio thread), and the newest value takes effect at its OWN frame:
 *  the first points keep theirs, the later ones are coalesced and the newest is written last. */
void Vst3HostTest::testAFullParameterQueueKeepsTheNewestValue()
{
	MappingController controller;
	MidiControllerMap map;
	map.build(&controller, 0);
	constexpr int Frames = 1024;
	constexpr int Events = kMaxPointsPerParameter + 2;
	auto queue = std::make_unique<MidiQueue>();
	for (int i = 0; i < Events; ++i)
	{
		const bool newest = i == Events - 1;
		QVERIFY(queue->push({static_cast<std::uint8_t>(MidiControlChange), 3, 74,
			static_cast<std::uint8_t>(newest ? 127 : 0), 100 * (i + 1)}));
	}
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	Steinberg::Vst::EventList events{kMaxMidiEventsPerBlock};
	Steinberg::Vst::ParameterChanges changes(4);
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, events, 0, Frames, &map, &changes), Events);
	auto* timbre = queueFor(changes, 74);
	QVERIFY(timbre != nullptr);
	QCOMPARE(timbre->getPointCount(), kMaxPointsPerParameter);
	QCOMPARE(pointOf(timbre, 0), std::make_pair(Steinberg::int32{100}, 0.0));
	QCOMPARE(pointOf(timbre, kMaxPointsPerParameter - 1), std::make_pair(Steinberg::int32{100 * Events}, 1.0));
}

/*! Cluster 1786: a block that pushes more MIDI than the event list holds leaves the rest in the
 *  queue, where the frame offset it was pushed with belongs to the block that has just ended. In
 *  the next block that offset names a different instant - and the note-off the next block pushes
 *  for the same key sorts BEFORE the leftover note-on, so the note never releases. The leftovers
 *  are delivered at the first frame of the block that finally has room for them instead. */
void Vst3HostTest::testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart()
{
	constexpr int Frames = TestFrames;
	auto queue = std::make_unique<MidiQueue>();
	// A block with one event more than the list holds: the note-on at 200 is left over.
	for (int i = 0; i < kMaxMidiEventsPerBlock; ++i)
	{
		QVERIFY(queue->push({static_cast<std::uint8_t>(MidiNoteOff), 0, static_cast<std::uint8_t>(i % 128), 0, 10}));
	}
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiNoteOn), 0, 60, 100, 200}));
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	Steinberg::Vst::EventList first{kMaxMidiEventsPerBlock};
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, first, 0, Frames), kMaxMidiEventsPerBlock);
	QCOMPARE(first.getEventCount(), kMaxMidiEventsPerBlock);
	Steinberg::Vst::Event own{};
	QCOMPARE(first.getEvent(0, own), Steinberg::kResultOk);
	QCOMPARE(own.sampleOffset, 10);  // an event its own block had room for keeps its frame

	// The next block pushes the note-off for key 60 at frame 100.
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiNoteOff), 0, 60, 0, 100}));
	Steinberg::Vst::EventList second{kMaxMidiEventsPerBlock};
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, second, 0, Frames), 2);
	QCOMPARE(second.getEventCount(), 2);
	Steinberg::Vst::Event carried{};
	QCOMPARE(second.getEvent(0, carried), Steinberg::kResultOk);
	QCOMPARE(carried.sampleOffset, 0);  // NOT 200: that offset is of a block that has passed
	QCOMPARE(carried.type, Steinberg::Vst::Event::kNoteOnEvent);
	QCOMPARE(carried.noteOn.pitch, static_cast<Steinberg::int16>(60));
	Steinberg::Vst::Event fresh{};
	QCOMPARE(second.getEvent(1, fresh), Steinberg::kResultOk);
	QCOMPARE(fresh.sampleOffset, 100);  // its own block's frame is untouched
	QCOMPARE(fresh.type, Steinberg::Vst::Event::kNoteOffEvent);
}

/*! Cluster 1786 round 2: what a full block leaves behind is a COUNT of events, spent one pop at a
 *  time, not a remembered queue position. A mark that outlived its events, or a comparison against
 *  a remembered position - which wraps once the positions are more than 2^31 past it - would
 *  rebase events a later block pushed, and the Audio Unit host pops this same queue without ever
 *  marking it. So: the one carried event is spent by the next block, events keep their own frame
 *  while the positions run over four laps of the ring, a never-marked queue keeps them without
 *  limit, and a sustained burst re-marks only what is still queued. */
void Vst3HostTest::testMidiCarryIsConsumedExactlyOverManyQueuePositions()
{
	constexpr int ChunksPerLap = static_cast<int>(kMidiQueueCapacity) / kMaxMidiEventsPerBlock;
	auto queue = std::make_unique<MidiQueue>();
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);

	// One overflowing block marks the event it could not take; that mark is spent by it.
	for (int i = 0; i < kMaxMidiEventsPerBlock; ++i)
	{
		QVERIFY(queue->push({static_cast<std::uint8_t>(MidiNoteOff), 0, static_cast<std::uint8_t>(i % 128), 0, 10}));
	}
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiNoteOn), 0, 60, 100, 200}));
	Steinberg::Vst::EventList full{kMaxMidiEventsPerBlock};
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, full, 0, TestFrames), kMaxMidiEventsPerBlock);
	QCOMPARE(drainAllAtFrame(*queue, scratch, 0), 1);  // the carried note-on, at the next block's start

	// Nothing is carried from here on: every event keeps its own frame over four laps of the ring.
	for (int chunk = 0; chunk < 4 * ChunksPerLap; ++chunk)
	{
		QCOMPARE(pushAndDrainAtFrame(*queue, scratch, kMaxMidiEventsPerBlock, 17), kMaxMidiEventsPerBlock);
	}

	// A queue that is never marked - the Audio Unit host's - keeps every offset it is given.
	auto unmarked = std::make_unique<MidiQueue>();
	for (int chunk = 0; chunk < 4 * ChunksPerLap; ++chunk)
	{
		QCOMPARE(pushAndDrainAtFrame(*unmarked, scratch, kMaxMidiEventsPerBlock, 23), kMaxMidiEventsPerBlock);
	}

	// A sustained burst re-marks only what is still queued: 300 pushed, 256 taken, the 44 left are
	// carried into the next block, and the block after that carries nothing.
	auto burst = std::make_unique<MidiQueue>();
	QCOMPARE(pushAndDrainAtFrame(*burst, scratch, 300, 10), kMaxMidiEventsPerBlock);
	QCOMPARE(drainAllAtFrame(*burst, scratch, 0), 44);
	QCOMPARE(pushAndDrainAtFrame(*burst, scratch, 1, 17), 1);
}

void Vst3HostTest::testMidiFreshOffsetAfterConsumedCarryAndHalfCycle()
{
	constexpr int Queued = kMaxMidiEventsPerBlock + 1;
	auto queue = std::make_unique<MidiQueue>();
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	QCOMPARE(pushAndDrainAtFrame(*queue, scratch, Queued, 10), kMaxMidiEventsPerBlock);
	QCOMPARE(drainAllAtFrame(*queue, scratch, 0), 1);

	// The old position marker would still be Queued. Skip a half-cycle plus one
	// without modifying any carry state, then run the actual next VST3 drain.
	MidiQueueTestAccess::seedEmpty(*queue, Queued + MidiCounterSignBoundary + 1);
	QCOMPARE(pushAndDrainAtFrame(*queue, scratch, 1, 17), 1);
}

void Vst3HostTest::testMidiUnmarkedQueueKeepsFreshOffsetsAtCounterBoundaries()
{
	auto queue = std::make_unique<MidiQueue>();
	// Like the Audio Unit host, consume directly and never mark a carry.
	for (const auto start : {MidiCounterSignBoundary + 1, MidiCounterLastPosition})
	{
		MidiQueueTestAccess::seedEmpty(*queue, start);
		QVERIFY(queue->push({MidiNoteOn, 0, 60, 100, 19}));
		QVERIFY(queue->push({MidiNoteOff, 0, 60, 0, 23}));
		MidiEventIn event;
		QVERIFY(queue->pop(&event));
		QCOMPARE(event.frameOffset, 19);
		QVERIFY(queue->pop(&event));
		QCOMPARE(event.frameOffset, 23);
		QVERIFY(!queue->pop(&event));
	}
}

void Vst3HostTest::testMidiCarryAcrossCounterWrap()
{
	auto queue = std::make_unique<MidiQueue>();
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	// After the full drain, two events remain at positions UINT32_MAX and 0.
	MidiQueueTestAccess::seedEmpty(*queue, MidiCounterLastPosition - kMaxMidiEventsPerBlock);
	QCOMPARE(pushAndDrainAtFrame(*queue, scratch, kMaxMidiEventsPerBlock + 2, 19), kMaxMidiEventsPerBlock);
	QVERIFY(queue->push({MidiNoteOff, 0, 60, 0, 10}));
	Steinberg::Vst::EventList events{kMaxMidiEventsPerBlock};
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, events, 0, TestFrames), 3);
	Steinberg::Vst::Event event{};
	for (int i = 0; i < 2; ++i)
	{
		QCOMPARE(events.getEvent(i, event), Steinberg::kResultOk);
		QCOMPARE(event.type, Steinberg::Vst::Event::kNoteOnEvent);
		QCOMPARE(event.sampleOffset, 0);
	}
	QCOMPARE(events.getEvent(2, event), Steinberg::kResultOk);
	QCOMPARE(event.type, Steinberg::Vst::Event::kNoteOffEvent);
	QCOMPARE(event.sampleOffset, 10);

	QCOMPARE(pushAndDrainAtFrame(*queue, scratch, kMaxMidiEventsPerBlock + 1, 19), kMaxMidiEventsPerBlock);
	queue->reset();  // Discard a still-pending carry, as the VST3 host does during release.
	QCOMPARE(pushAndDrainAtFrame(*queue, scratch, 1, 29), 1);
}

void Vst3HostTest::testMidiEmptyAtCounterSignBoundary()
{
	auto queue = std::make_unique<MidiQueue>();
	MidiQueueTestAccess::seedEmpty(*queue, MidiCounterSignBoundary - 1);
	MidiEventIn event;
	QVERIFY(!queue->pop(&event));
	QVERIFY(queue->push({MidiNoteOn, 0, 60, 100, 19}));
	QVERIFY(queue->pop(&event));
	QCOMPARE(event.frameOffset, 19);
	QVERIFY(!queue->pop(&event));
}

void Vst3HostTest::testMidiFullAtCounterSignBoundary()
{
	auto queue = std::make_unique<MidiQueue>();
	MidiQueueTestAccess::seedEmpty(*queue, MidiCounterSignBoundary - static_cast<std::uint32_t>(kMidiQueueCapacity));
	for (std::size_t i = 0; i < kMidiQueueCapacity; ++i)
	{
		QVERIFY(queue->push({MidiNoteOn, 0, 60, 100, 19}));
	}
	QVERIFY(!queue->push({MidiNoteOff, 0, 60, 0, 23}));
	MidiEventIn event;
	QVERIFY(queue->pop(&event));
	QCOMPARE(event.frameOffset, 19);
	QVERIFY(queue->push({MidiNoteOff, 0, 60, 0, 23}));
}

void Vst3HostTest::testAliasedControllersKeepNewestDeferredPoint()
{
	AliasedMappingController controller;
	MidiControllerMap map;
	map.build(&controller, 0);
	constexpr int Frames = 1024;
	auto queue = std::make_unique<MidiQueue>();
	for (int i = 0; i < kMaxPointsPerParameter - 1; ++i)
	{
		QVERIFY(queue->push({static_cast<std::uint8_t>(MidiControlChange), 3, 74, 0, 100 * (i + 1)}));
	}
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiControlChange), 3, 74, 0, 500}));
	QVERIFY(queue->push({static_cast<std::uint8_t>(MidiControlChange), 3, 75, 127, 600}));
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	Steinberg::Vst::EventList events{kMaxMidiEventsPerBlock};
	Steinberg::Vst::ParameterChanges changes(4);
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, events, 0, Frames, &map, &changes), kMaxPointsPerParameter + 1);
	auto* timbre = queueFor(changes, 74);
	QVERIFY(timbre != nullptr);
	QCOMPARE(timbre->getPointCount(), kMaxPointsPerParameter);
	QCOMPARE(pointOf(timbre, kMaxPointsPerParameter - 1), std::make_pair(Steinberg::int32{600}, 1.0));
}

void Vst3HostTest::testRebuildingControllerMapClearsDeferredPoints()
{
	MappingController controller;
	MidiControllerMap map;
	map.build(&controller, 0);
	Steinberg::Vst::ParameterChanges changes(4);
	const MidiEventIn timbre{static_cast<std::uint8_t>(MidiControlChange), 3, 74, 0, 0};
	for (int i = 0; i < kMaxPointsPerParameter; ++i) { QVERIFY(map.apply(timbre, &changes, 100 * (i + 1))); }
	auto* queue = queueFor(changes, 74);
	QVERIFY(queue != nullptr);
	QVERIFY(queue->getPointCount() > 0);

	map.build(&controller, 0);
	MidiQueue emptyQueue;
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	Steinberg::Vst::EventList events{kMaxMidiEventsPerBlock};
	Steinberg::Vst::ParameterChanges nextChanges(4);
	QCOMPARE(drainMidiIntoEventList(emptyQueue, scratch, events, 0, 1024, &map, &nextChanges), 0);
	QCOMPARE(nextChanges.getParameterCount(), 0);
}

void Vst3HostTest::testPrepareRejectsInvalidRequests()
{
	QString error;
	QVERIFY2(!m_plugin.prepare(TestSampleRate, 1'048'577, &error), qPrintable(error));
	QVERIFY(!m_plugin.isPrepared());
	QVERIFY(!error.isEmpty());

	QVERIFY(!m_plugin.prepare(std::numeric_limits<double>::quiet_NaN(), TestBlockSize, &error));
	QVERIFY(!m_plugin.isPrepared());
	QVERIFY(!m_plugin.prepare(std::numeric_limits<double>::infinity(), TestBlockSize, &error));
	QVERIFY(!m_plugin.isPrepared());
}

/*! 0.5.0 W5: a plug-in that queries the handler it was given for its own interfaces gets them.
 *  queryInterface() returned kNoInterface for EVERY iid, including the two this object
 *  implements, so a plug-in could not confirm it has a component handler at all. */
void Vst3HostTest::testComponentHandlerAnswersInterfaceQueries()
{
	std::atomic<float> values[2] = {0.f, 0.f};
	const std::vector<std::pair<std::uint32_t, std::size_t>> indexById = {{1, 1}};
	auto* handler = new Vst3ComponentHandler{values, &indexById};

	void* queried = nullptr;
	QCOMPARE(handler->queryInterface(Steinberg::Vst::IComponentHandler::iid, &queried),
		Steinberg::kResultOk);
	QVERIFY(queried != nullptr);
	QCOMPARE(queried, static_cast<void*>(static_cast<Steinberg::Vst::IComponentHandler*>(handler)));
	handler->release();

	queried = nullptr;
	QCOMPARE(handler->queryInterface(Steinberg::FUnknown::iid, &queried), Steinberg::kResultOk);
	QVERIFY(queried != nullptr);
	handler->release();

	// an interface this object does not implement still reports kNoInterface,
	// and never leaves a dangling pointer in the caller's out-parameter
	queried = reinterpret_cast<void*>(0x1);
	QCOMPARE(handler->queryInterface(Steinberg::Vst::IMidiMapping::iid, &queried),
		Steinberg::kNoInterface);
	QVERIFY(queried == nullptr);

	QCOMPARE(handler->queryInterface(Steinberg::Vst::IComponentHandler::iid, nullptr),
		Steinberg::kInvalidArgument);

	// the reference count the successful queries took is still owned here
	handler->release();
}

/*! BUG 6 (new-p12-290): a faulty editor that asks the host's frame for an interface through a null
 *  out-pointer is refused with kInvalidArgument, as the component handler refuses it. The frame's
 *  queryInterface() stored through the null pointer and crashed the host. The frame is reached the
 *  way an editor reaches it: the session hands it to the view, and the view keeps it. */
void Vst3HostTest::testEditorFrameRefusesANullOutPointer()
{
	FrameProbeController controller;
	Vst3EditorSession session(&controller);
	session.setWindowSystem(PluginWindowSystem::X11);
	QString error;
	QVERIFY2(session.open(reinterpret_cast<void*>(1), &error), qPrintable(error));
	auto* frame = controller.m_view.frame();
	QVERIFY(frame != nullptr);

	QCOMPARE(frame->queryInterface(Steinberg::IPlugFrame::iid, nullptr), Steinberg::kInvalidArgument);
	QCOMPARE(frame->queryInterface(Steinberg::FUnknown::iid, nullptr), Steinberg::kInvalidArgument);

	// a valid query still answers with the frame, and the reference it takes is the caller's to release
	void* queried = nullptr;
	QCOMPARE(frame->queryInterface(Steinberg::IPlugFrame::iid, &queried), Steinberg::kResultOk);
	QCOMPARE(queried, static_cast<void*>(frame));
	frame->release();

	// an interface the frame does not implement still reports kNoInterface and leaves no pointer behind
	queried = reinterpret_cast<void*>(0x1);
	QCOMPARE(frame->queryInterface(Steinberg::IPlugView::iid, &queried), Steinberg::kNoInterface);
	QVERIFY(queried == nullptr);

	session.close();
}

/*! Cluster 5218: Linux::TimerInterval is a uint64, the run loop's period a uint32, and QTimer's
 *  interval a signed int. The adapter's uint32 cast shortened 2^32 ms to 0 - which the run loop runs
 *  as 1 ms, so an editor's 49-day timer became a spin - and 2^31 ms then reached Qt as a negative
 *  interval, which Qt answers with a timer that never starts (6.10 and later: a warning and 1 ms).
 *  A period the run loop cannot honour is refused instead, and no handler is kept. */
void Vst3HostTest::testEditorTimerPeriodPastQtsSignedIntervalIsRefused()
{
	FrameProbeController controller;
	Vst3EditorSession session(&controller);
	session.setWindowSystem(PluginWindowSystem::X11);
	QString error;
	QVERIFY2(session.open(reinterpret_cast<void*>(1), &error), qPrintable(error));
	Steinberg::IPlugFrame* frame = controller.m_view.frame();
	QVERIFY(frame != nullptr);
	// The run loop is asked for by its UID, spelled here for the reason Vst3EditorSession.cpp
	// spells it: the SDK declares Linux::IRunLoop on every platform but defines its ::iid only
	// when it builds for Linux (public.sdk/source/common/commoniids.cpp), so naming it would not
	// link elsewhere. The interface itself is what an editor asks the frame for.
	const Steinberg::TUID runLoopIid = INLINE_UID(0x18C35366, 0x97764F1A, 0x9C5B8385, 0x7A871389);
	Steinberg::Linux::IRunLoop* loop = nullptr;
	QCOMPARE(frame->queryInterface(runLoopIid, reinterpret_cast<void**>(&loop)), Steinberg::kResultOk);
	QVERIFY(loop != nullptr);

	TimerProbeHandler handler;
	const auto widest = static_cast<Steinberg::Linux::TimerInterval>(std::numeric_limits<int>::max());
	QCOMPARE(loop->registerTimer(&handler, widest + 1), Steinberg::kInvalidArgument);
	QCOMPARE(session.runLoopTimers(), 0);
	// 2^32 ms is the value the adapter's cast to uint32 turned into 0 ms, which the run loop
	// clamps to 1 ms: a period that asks for a timer is never shortened into a faster one.
	QCOMPARE(loop->registerTimer(&handler, Steinberg::Linux::TimerInterval{1} << 32),
		Steinberg::kInvalidArgument);
	QCOMPARE(session.runLoopTimers(), 0);

	// The widest period the run loop can honour still registers, and unregisters.
	QCOMPARE(loop->registerTimer(&handler, widest), Steinberg::kResultOk);
	QCOMPARE(session.runLoopTimers(), 1);
	QCOMPARE(loop->unregisterTimer(&handler), Steinberg::kResultOk);
	QCOMPARE(session.runLoopTimers(), 0);
	QCOMPARE(session.timerDeliveries(), 0u);
	QCOMPARE(handler.ticks, 0);

	loop->release();
	session.close();
}

/*! Luna cluster 3625: a plug-in or a caller that reports a value with no
 *  meaning - NaN, or a double that overflows float - cannot have it stored in
 *  the parameter array the audio thread reads: std::clamp() passes NaN through
 *  (both of its comparisons are false for it), so nothing rejected it. */
void Vst3HostTest::testNonFiniteParameterValuesAreRefused()
{
	// the host's own setter: the last good value stays
	m_plugin.setParamNormalized(GainParamId, 0.5f);
	m_plugin.setParamNormalized(GainParamId, std::numeric_limits<float>::quiet_NaN());
	QCOMPARE(m_plugin.paramNormalized(GainParamId), 0.5f);
	m_plugin.setParamNormalized(GainParamId, std::numeric_limits<float>::infinity());
	QCOMPARE(m_plugin.paramNormalized(GainParamId), 0.5f);
	m_plugin.setParamNormalized(GainParamId, -std::numeric_limits<float>::infinity());
	QCOMPARE(m_plugin.paramNormalized(GainParamId), 0.5f);

	// a plug-in's own edits, through the handler it was given
	std::atomic<float> values[2] = {0.f, 0.25f};
	const std::vector<std::pair<std::uint32_t, std::size_t>> indexById = {{0, 0}, {1, 1}};
	auto* handler = new Vst3ComponentHandler{values, &indexById};

	QCOMPARE(handler->performEdit(1, 2.5), Steinberg::kResultOk);
	QCOMPARE(values[1].load(), 1.0f);
	QCOMPARE(handler->performEdit(1, -1.0), Steinberg::kResultOk);
	QCOMPARE(values[1].load(), 0.0f);
	QCOMPARE(handler->performEdit(1, std::numeric_limits<double>::quiet_NaN()),
		Steinberg::kResultOk);
	QCOMPARE(values[1].load(), 0.0f);
	QCOMPARE(handler->performEdit(1, std::numeric_limits<double>::infinity()),
		Steinberg::kResultOk);
	QCOMPARE(values[1].load(), 0.0f);
	QCOMPARE(handler->performEdit(1, 1.0e300), Steinberg::kResultOk); // overflows float
	QCOMPARE(values[1].load(), 1.0f);
	handler->release();
}

void Vst3HostTest::testReprepareGateQuiescesAllActiveAudioCalls()
{
	AudioProcessGate gate;
	QVERIFY(gate.tryEnterAudioProcess());
	QVERIFY(gate.tryEnterAudioProcess());

	std::atomic<bool> started{false};
	std::atomic<bool> finished{false};
	std::thread reconfigure([&] {
		started.store(true, std::memory_order_release);
		gate.beginReconfigure();
		finished.store(true, std::memory_order_release);
		gate.endReconfigure();
	});
	while (!started.load(std::memory_order_acquire)) { std::this_thread::yield(); }
	while (!gate.reconfigurationPending() && !finished.load(std::memory_order_acquire))
	{
		std::this_thread::yield();
	}
	const bool pending = gate.reconfigurationPending();
	const bool waitedForBoth = !finished.load(std::memory_order_acquire);
	const bool refusedDuringReconfigure = !gate.tryEnterAudioProcess();
	if (!refusedDuringReconfigure) { gate.leaveAudioProcess(); }
	gate.leaveAudioProcess();
	const bool waitedForLastCall = !finished.load(std::memory_order_acquire);
	gate.leaveAudioProcess();
	reconfigure.join();

	QVERIFY(pending);
	QVERIFY(waitedForBoth);
	QVERIFY(refusedDuringReconfigure);
	QVERIFY(waitedForLastCall);
	QVERIFY(finished.load(std::memory_order_acquire));

	lmms::test::resetAllocationCount();
	lmms::test::tlCountAllocations = true;
	const bool admitted = gate.tryEnterAudioProcess();
	if (admitted) { gate.leaveAudioProcess(); }
	lmms::test::tlCountAllocations = false;
	QVERIFY(admitted);
	QCOMPARE(lmms::test::tlAllocationCount, std::uint64_t{0});
}

void Vst3HostTest::testDroppedOutputCounterUsesAtomicAccess()
{
	const auto sourceRoot = QDir{QCoreApplication::applicationDirPath()};
	const auto readSource = [&sourceRoot](const QString& relativePath) -> QByteArray
	{
		QFile file{sourceRoot.absoluteFilePath(relativePath)};
		if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { return {}; }
		return file.readAll();
	};
	const auto internals = readSource(QStringLiteral("../../plugins/Vst3Effect/Vst3HostInternals.h"));
	const auto host = readSource(QStringLiteral("../../plugins/Vst3Effect/Vst3Host.cpp"));
	const auto reports = readSource(QStringLiteral("../../plugins/Vst3Effect/Vst3HostReports.cpp"));
	QVERIFY(!internals.isEmpty());
	QVERIFY(!host.isEmpty());
	QVERIFY(!reports.isEmpty());
	QVERIFY(internals.contains("std::atomic<std::uint64_t> droppedOutput{0};"));
	QVERIFY(host.contains("d.droppedOutput.store(0, std::memory_order_relaxed);"));
	QVERIFY(host.contains("droppedOutput.fetch_add(1, std::memory_order_relaxed);"));
	QVERIFY(reports.contains("m_impl->droppedOutput.load(std::memory_order_relaxed)"));
}

void Vst3HostTest::testDroppedMidiCounterUsesAtomicAccess()
{
	const auto sourceRoot = QDir{QCoreApplication::applicationDirPath()};
	const auto readSource = [&sourceRoot](const QString& relativePath) -> QByteArray
	{
		QFile file{sourceRoot.absoluteFilePath(relativePath)};
		if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { return {}; }
		return file.readAll();
	};
	const auto internals = readSource(QStringLiteral("../../plugins/Vst3Effect/Vst3HostInternals.h"));
	const auto host = readSource(QStringLiteral("../../plugins/Vst3Effect/Vst3Host.cpp"));
	const auto parameters = readSource(QStringLiteral("../../plugins/Vst3Effect/Vst3HostParameters.cpp"));
	QVERIFY(!internals.isEmpty());
	QVERIFY(!host.isEmpty());
	QVERIFY(!parameters.isEmpty());
	// Several MIDI producers increment this while diagnostics reads it, so the counter itself must
	// be atomic; a plain integer is a C++ data race even when no test can schedule it.
	QVERIFY(internals.contains("std::atomic<std::uint64_t> droppedMidi{0};"));
	QVERIFY(parameters.contains("++d.droppedMidi"));
	QVERIFY(host.contains("d.droppedMidi = 0;"));
	QVERIFY(parameters.contains("return m_impl->droppedMidi;"));
}

/*! 0.5.0 MX-120 round 2 (Luna DISPUTE, new-p9-509): a retrigger of a key whose first voice is still in its
 *  release tail starts a NEW VST3 note id. The first note-off and the expression sent in its tail name the
 *  first note; the retrigger's note-on and the expression after it name the new one, so the two voices never
 *  share an id. */
void Vst3HostTest::testRetriggerGetsANewNoteId()
{
	constexpr int Frames = 1024;
	const auto noteAt = [](int type, int frame, int velocity) {
		return MidiEventIn{static_cast<std::uint8_t>(type), 3, 60, static_cast<std::uint8_t>(velocity), frame, true};
	};
	const auto expressionAt = [](int frame, double value) {
		return MidiEventIn{kNoteExpressionMidiType, 3, 60, 0, frame, true, 7, value};
	};
	auto queue = std::make_unique<MidiQueue>();
	QVERIFY(queue->push(noteAt(MidiNoteOn, 0, 100)));          // voice A starts
	QVERIFY(queue->push(noteAt(MidiNoteOff, 100, 0)));         // voice A is released; its tail still answers to its id
	QVERIFY(queue->push(expressionAt(150, 0.25)));             // in the tail: names voice A
	QVERIFY(queue->push(noteAt(MidiNoteOn, 200, 100)));        // the retrigger: voice B while A is still releasing
	QVERIFY(queue->push(expressionAt(300, 0.75)));             // after the retrigger: names voice B
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	Steinberg::Vst::EventList events{kMaxMidiEventsPerBlock};
	QCOMPARE(drainMidiIntoEventList(*queue, scratch, events, 0, Frames), 5);
	QCOMPARE(events.getEventCount(), 5);

	Steinberg::Vst::Event firstOn{};
	Steinberg::Vst::Event release{};
	Steinberg::Vst::Event tail{};
	Steinberg::Vst::Event retrigger{};
	Steinberg::Vst::Event after{};
	QCOMPARE(events.getEvent(0, firstOn), Steinberg::kResultOk);
	QCOMPARE(events.getEvent(1, release), Steinberg::kResultOk);
	QCOMPARE(events.getEvent(2, tail), Steinberg::kResultOk);
	QCOMPARE(events.getEvent(3, retrigger), Steinberg::kResultOk);
	QCOMPARE(events.getEvent(4, after), Steinberg::kResultOk);
	QCOMPARE(firstOn.type, Steinberg::Vst::Event::kNoteOnEvent);
	QCOMPARE(release.type, Steinberg::Vst::Event::kNoteOffEvent);
	QCOMPARE(tail.type, Steinberg::Vst::Event::kNoteExpressionValueEvent);
	QCOMPARE(retrigger.type, Steinberg::Vst::Event::kNoteOnEvent);
	QCOMPARE(after.type, Steinberg::Vst::Event::kNoteExpressionValueEvent);

	const auto voiceA = firstOn.noteOn.noteId;
	const auto voiceB = retrigger.noteOn.noteId;
	QVERIFY2(voiceA >= 0 && voiceB >= 0, "a plug-in with note expressions must get a note id on every note");
	QVERIFY2(voiceA != voiceB, "the retrigger reused the released voice's note id");
	QCOMPARE(release.noteOff.noteId, voiceA);
	QCOMPARE(tail.noteExpressionValue.noteId, voiceA);
	QCOMPARE(after.noteExpressionValue.noteId, voiceB);
}

/*! new-p16-261: std::clamp does not sanitize NaN - both of its comparisons are false - so a
 *  non-finite note-expression value passed through it unchanged, outside the [0,1] a VST3 note
 *  expression value is defined on. The host refuses it, as it already refuses an expression with
 *  no note id, and as the modulation layer already refuses a non-finite project value
 *  (ModulationLayer.cpp:101). A finite value, including one an infinity saturates to, keeps the
 *  clamp's behaviour exactly. */
void Vst3HostTest::testNonFiniteNoteExpressionIsNotCarried()
{
	constexpr int Frames = 1024;
	const auto nan = std::numeric_limits<double>::quiet_NaN();
	const auto infinity = std::numeric_limits<double>::infinity();
	const MidiEventIn nanExpression{kNoteExpressionMidiType, 3, 60, 0, 10, true, 7, nan};
	Steinberg::Vst::Event converted{};
	QVERIFY2(!midiToVst3Event(nanExpression, 0, 5, &converted),
		"a NaN note-expression value named no value, yet the host carried it to the plug-in");

	const auto noteAt = [](int type, int frame, int velocity) {
		return MidiEventIn{static_cast<std::uint8_t>(type), 3, 60, static_cast<std::uint8_t>(velocity), frame, true};
	};
	const auto expressionAt = [](int frame, double value) {
		return MidiEventIn{kNoteExpressionMidiType, 3, 60, 0, frame, true, 7, value};
	};
	auto queue = std::make_unique<MidiQueue>();
	QVERIFY(queue->push(noteAt(MidiNoteOn, 0, 100)));
	QVERIFY(queue->push(expressionAt(10, nan)));        // refused: it names no value
	QVERIFY(queue->push(expressionAt(20, 0.5)));        // carried unchanged
	QVERIFY(queue->push(expressionAt(30, 2.0)));        // out of range: clamped, as before
	QVERIFY(queue->push(expressionAt(40, infinity)));   // saturated, as before
	QVERIFY(queue->push(expressionAt(50, -infinity)));  // saturated, as before
	std::vector<MidiEventIn> scratch(kMaxMidiEventsPerBlock);
	Steinberg::Vst::EventList events{kMaxMidiEventsPerBlock};

	// Audio thread: the refusal is two comparisons on a double - it allocates and frees nothing.
	lmms::test::resetAllocationCount();
	lmms::test::tlCountAllocations = true;
	const int drained = drainMidiIntoEventList(*queue, scratch, events, 0, Frames);
	lmms::test::tlCountAllocations = false;
	QCOMPARE(lmms::test::tlAllocationCount, std::uint64_t{0});
	QCOMPARE(lmms::test::tlFreeCount, std::uint64_t{0});

	QCOMPARE(drained, 6);
	QCOMPARE(events.getEventCount(), 5);  // the NaN expression is the one event that is not carried
	Steinberg::Vst::Event event{};
	QCOMPARE(events.getEvent(0, event), Steinberg::kResultOk);
	QCOMPARE(event.type, Steinberg::Vst::Event::kNoteOnEvent);
	QCOMPARE(events.getEvent(1, event), Steinberg::kResultOk);
	QCOMPARE(event.type, Steinberg::Vst::Event::kNoteExpressionValueEvent);
	QCOMPARE(event.noteExpressionValue.value, 0.5);
	QCOMPARE(events.getEvent(2, event), Steinberg::kResultOk);
	QCOMPARE(event.noteExpressionValue.value, 1.0);
	QCOMPARE(events.getEvent(3, event), Steinberg::kResultOk);
	QCOMPARE(event.noteExpressionValue.value, 1.0);
	QCOMPARE(events.getEvent(4, event), Steinberg::kResultOk);
	QCOMPARE(event.noteExpressionValue.value, 0.0);
}

/*! An editor view whose platform support and attach can each be refused, for the editor's refusal paths. */
class RefusingPlugView : public Steinberg::IPlugView
{
public:
	RefusingPlugView(bool embeds, bool attaches) : m_embeds(embeds), m_attaches(attaches) {}

	Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void**) override { return Steinberg::kNoInterface; }
	Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
	Steinberg::uint32 PLUGIN_API release() override { return 1; }
	Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString) override
	{
		return m_embeds ? Steinberg::kResultTrue : Steinberg::kResultFalse;
	}
	Steinberg::tresult PLUGIN_API attached(void*, Steinberg::FIDString) override
	{
		return m_attaches ? Steinberg::kResultOk : Steinberg::kResultFalse;
	}
	Steinberg::tresult PLUGIN_API removed() override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API onWheel(float) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API onKeyDown(Steinberg::char16, Steinberg::int16, Steinberg::int16) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API onKeyUp(Steinberg::char16, Steinberg::int16, Steinberg::int16) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API getSize(Steinberg::ViewRect*) override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect*) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API onFocus(Steinberg::TBool) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API setFrame(Steinberg::IPlugFrame*) override { return Steinberg::kResultOk; }
	Steinberg::tresult PLUGIN_API canResize() override { return Steinberg::kResultFalse; }
	Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect*) override { return Steinberg::kResultOk; }

private:
	bool m_embeds;
	bool m_attaches;
};

//! An edit controller whose editor is the view it was given (nullptr: no editor view at all).
class ViewingController : public MappingController
{
public:
	explicit ViewingController(Steinberg::IPlugView* view) : m_view(view) {}
	Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString) override { return m_view; }

private:
	Steinberg::IPlugView* m_view;
};

/*! The editor's refusals name their reason through an optional error string, and the string may be null:
 *  every failure path (no edit controller, no window to embed in, no editor view, a view that cannot embed,
 *  an attach that is refused) must refuse cleanly without writing through a null pointer, and a caller that
 *  asks for the reason gets it. The failure paths wrote through the pointer unconditionally, so a null error
 *  crashed the host. */
void Vst3HostTest::testEditorRefusalWithoutAnErrorStringDoesNotCrash()
{
	void* const standInWindow = reinterpret_cast<void*>(std::uintptr_t{0x2a});

	HostedPlugin unloaded;
	QVERIFY(!unloaded.openEditor(standInWindow, nullptr));
	QVERIFY(!unloaded.editorOpen());
	QString error;
	QVERIFY(!unloaded.openEditor(standInWindow, &error));
	QVERIFY(!unloaded.editorOpen());
	QCOMPARE(error, QStringLiteral("the plug-in has no edit controller"));

	// Each refusal, first with no error string (must not crash), then with one (must name the reason).
	const auto refuse = [&](Vst3EditorSession& session, const char* reason)
	{
		QVERIFY(!session.open(standInWindow, nullptr));
		QVERIFY(!session.isOpen());
		QString named;
		QVERIFY(!session.open(standInWindow, &named));
		QVERIFY(!session.isOpen());
		QVERIFY2(named.contains(QLatin1String(reason)), qPrintable(named));
	};

	Vst3EditorSession noController(nullptr);
	noController.setWindowSystem(PluginWindowSystem::X11);
	refuse(noController, "no edit controller");

	MappingController noView;
	Vst3EditorSession noWindow(&noView);
	noWindow.setWindowSystem(PluginWindowSystem::None);
	refuse(noWindow, "no native window a plug-in editor can embed in");

	Vst3EditorSession createViewEmpty(&noView);
	createViewEmpty.setWindowSystem(PluginWindowSystem::X11);
	refuse(createViewEmpty, "offers no editor view");

	RefusingPlugView cannotEmbed(false, true);
	ViewingController embedsNot(&cannotEmbed);
	Vst3EditorSession embedRefused(&embedsNot);
	embedRefused.setWindowSystem(PluginWindowSystem::X11);
	refuse(embedRefused, "cannot embed on");

	RefusingPlugView attachRefused(true, false);
	ViewingController attachRefusedController(&attachRefused);
	Vst3EditorSession attachFails(&attachRefusedController);
	attachFails.setWindowSystem(PluginWindowSystem::X11);
	refuse(attachFails, "refused to attach");
}

} // namespace lmms::vst3

QTEST_GUILESS_MAIN(lmms::vst3::Vst3HostTest)

#include "Vst3HostTest.moc"
