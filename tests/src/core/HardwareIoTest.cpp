/*
 * HardwareIoTest.cpp - hardware outputs, cue mixes and hardware inserts (0.5.0 F1)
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

/*! 0.5.0 F1 (MX-040, MX-041, MX-036, MX-061). Channel 1 carries a constant 0.25 and channel 2 a
 *  varying signal, both at fader 0.5 into the master. Driven through the commands, as the menus drive
 *  them, and read back from the engine's hardware bus (HardwareOutputBus):
 *  - a routed channel plays on its pair after its fader; the master moves to its own pair or nowhere;
 *    a mono output takes the average; with nothing routed the bus is inactive (the old device path);
 *  - a cue mix sums its sends at its level, pre- or post-fader, follows solo and listen, and with
 *    listen_to cue the main output keeps the mix;
 *  - the routed render allocates nothing;
 *  - a hardware insert's ping, through a loop from its send pair back to its return, measures the round
 *    trip exactly, and delay compensation then counts it;
 *  - everything survives a save and load, and a project that uses none of it saves none of it;
 *  - destinations parse ("3/4", "3", a bus name, "none") and refuse what is not one;
 *  - audio.io_setup names the interface's channels and buses, a route can use a bus name, and one undo
 *    puts the setup back. */

#include <QtTest>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonDocument>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

#include "AllocationProbe.h"
#include "AudioBus.h"
#include "AudioInputPath.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioIoSetup.h"
#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "ConfigManager.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "FixedRateAudioDevice.h"
#include "HardwareInsert.h"
#include "HardwareIo.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "RealtimeExport.h"
#include "SampleBuffer.h"
#include "MixerListen.h"
#include "SampleFrame.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString ch(int index)
{
	return control::channelIdOf(Engine::mixer()->mixerChannel(index));
}

HardwareOutputBus& bus()
{
	return Engine::audioEngine()->hardwareOutputs();
}

float varying(int f)
{
	return static_cast<float>(((f * 131) % 2048) - 1024) / 2048.f;
}

//! One mixer period (channel 1 constant 0.25, channel 2 varying), then the bus flipped so it can be read.
std::vector<SampleFrame> period(Mixer* mixer)
{
	// Serial model prepass, as AudioEngine runs it once per period before mixing (consumes setter ramps).
	{
		auto changeGuard = Engine::audioEngine()->requestChangesGuard();
		Engine::audioEngine()->prepareAutomatableModelBuffers();
	}
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	std::vector<SampleFrame> out(fpp);
	std::vector<SampleFrame> one(fpp, SampleFrame(0.25f, 0.25f));
	std::vector<SampleFrame> two(fpp);
	for (f_cnt_t f = 0; f < fpp; ++f) { two[f] = SampleFrame(varying(f), -varying(f)); }
	SampleFrame* a[1] = {one.data()};
	SampleFrame* b[1] = {two.data()};
	bus().swap();  // a clean write side
	mixer->mixToChannel(AudioBus{a, 1, fpp}, 1);
	mixer->mixToChannel(AudioBus{b, 1, fpp}, 2);
	mixer->prepareMasterMix();
	zeroSampleFrames(out.data(), fpp);
	mixer->masterMix(out.data());
	AutomatableModel::incrementPeriodCounter();
	bus().swap();  // the period just mixed is the one the device would be fed
	return out;
}

//! Whether device channel @a channel carries @a level on every frame (with @a out the period's master).
bool channelAt(const std::vector<SampleFrame>& out, int channel, float level)
{
	for (f_cnt_t f = 0; f < static_cast<f_cnt_t>(out.size()); ++f)
	{
		if (std::abs(bus().sample(channel, f, out[f]) - level) > 1e-5f) { return false; }
	}
	return true;
}

bool ok(const QString& id, const QJsonObject& args)
{
	const ControlResult result = run(id, args);
	if (!result.ok) { qWarning("%s: %s", qPrintable(id), qPrintable(result.errorMessage)); }
	return result.ok;
}

//! Whether @a send carries @a value on both sides of every frame: the insert's dry send, not a click
//! on its first frame and not a blanked period.
bool sendCarries(const SampleFrame* send, f_cnt_t frames, float value)
{
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		const SampleFrame& frame = send[static_cast<std::size_t>(f)];
		if (std::abs(frame[0] - value) > 1e-6f || std::abs(frame[1] - value) > 1e-6f) { return false; }
	}
	return true;
}

/*! Replaces the engine's device for the length of one test and puts the original back even when an
 *  assertion returns early. storeAudioDevice() remembers the running device without deleting it;
 *  restoreAudioDevice() deletes the replacement and re-installs the original. The device is stopped
 *  again afterwards: this test drives the periods itself (initTestCase stops it). */
class DeviceReplacement
{
public:
	explicit DeviceReplacement(AudioEngine* engine) : m_engine(engine) { m_engine->storeAudioDevice(); }
	~DeviceReplacement()
	{
		m_engine->restoreAudioDevice();
		m_engine->audioDev()->stopProcessing();
	}
	DeviceReplacement(const DeviceReplacement&) = delete;
	DeviceReplacement& operator=(const DeviceReplacement&) = delete;

	//! Install a device that reports @a rate; the installed device is not started.
	void replaceAt(sample_rate_t rate)
	{
		m_engine->setAudioDevice(new test::FixedRateAudioDevice(m_engine, rate), false);
	}

private:
	AudioEngine* m_engine;
};

} // namespace

class HardwareIoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();

	void cleanupTestCase();

	void aRoutedChannelPlaysOnItsPairAfterItsFader();

	void theMasterMovesToItsOwnPair();

	void outOfRangeFrameReadsAsSilence();

	void cueMasterFieldsRequireACue();

	void aCueMixSumsItsSendsAtItsLevel();

	void invalidCueNumbersUseClampedDefaultNames();

	void aCueFollowsSoloAndListen();

	void theRoutedRenderAllocatesNothing();

	//! Q050-089.2: render.realtime's capture keeps the master from the song's first period, drops the delay
	//! compensation's head, ends at the end tick plus the tail and scales by the master gain - and the period
	//! that feeds it allocates nothing.
	void theRealtimeCaptureTrimsEndsAndAllocatesNothing();

	void aPingMeasuresTheLoopAndFeedsDelayCompensation();

	void masterHardwareInsertLatencyIsIncludedInTotal();

	/*! Cluster new-p9-40: an oversized latency_frames (2147483648) must be refused as
	 *  InvalidArgs, not silently fall back to the current setting via toInt(). The
	 *  current latency survives the refused call unchanged. */
	void oversizedInsertLatencyIsRefusedAndKeepsTheCurrentFigure();

	void aNonFiniteSavedMixDoesNotContaminateAudio();

	void malformedInsertLatencyUsesTheMeasuredFigure();

	void savedExtremeInsertLatencyIsBoundedToTheDelayLine();

	void savedInsertMeasurementAtAnotherSampleRateIsDiscarded();

	void liveInsertMeasurementIsDiscardedWhenSampleRateChanges();

	void measuredInsertLatencyIsDiscardedWhenItsRouteChanges();

	void malformedInsertMeasurementKeepsUnknownSentinel();

	void unparsableSavedLevelsUseTheirDefaults();

	void disablingAnInsertCancelsAnInProgressPing();

	void changingAnInsertRouteCancelsAnInProgressPing();

	/*! A period that carries no frames has nothing to send and no return to take: the ping waits
	 *  for a period that carries frames, so its click goes out instead of being written into a
	 *  send block nothing is played from (cluster new-p21-183). */
	void aZeroFramePeriodKeepsTheClickForTheNextPeriod();

	void changingReturnRouteDropsQueuedFrames();

	void destinationsParse();

	void theInterfaceIsNamedPerDeviceAndUndone();

	/*! Cluster new-p15-262: a 'buses' value that is not an array is refused as InvalidArgs before the
	 *  handler runs, so audioio::parseSide never reads it as an empty list; the stored buses and the
	 *  undo depth stay as they were. */
	void aWronglyTypedBusesFieldIsRefusedAndKeepsTheBuses();

	/*! A store that is set but is not a JSON object holds the setups of every device, and it is kept as it is:
	 *  a write or an undo refuses rather than read it as empty and store that empty object with its one new
	 *  entry, which would drop every other device's setup. */
	void aMalformedSetupStoreIsNeverReplaced();

	/*! A stored bus with a start near INT_MAX, a negative start or a width that is not 1 or 2 makes
	 *  `start + width` wrap past the range test, so the bus survives loading and its name then reads as
	 *  a destination no output can carry. The honest buses stay, the others are dropped, and the write
	 *  path refuses exactly the same bus (cluster new-p10-488). */
	void aCorruptStoredBusNeverBecomesADestination();

	/*! A restart is required whenever the CONFIGURED output count and the RUNNING
	 *  device's granted count differ - not only when this very call changed the
	 *  count. A saved setup that already asks for four outputs, met by a device
	 *  that granted a stereo pair, still needs a restart: reporting "none" while
	 *  the counts disagree tells the caller the running device matches what it
	 *  asked for, and it does not. */
	void aStillMismatchedOutputCountAsksForARestart();

	/*! Undo takes the ping back with it. The measurement lands a few periods later,
	 *  on the audio thread; an undo that restored the settings but left the ping
	 *  running would let it finish afterwards and write a measured latency into
	 *  the project the undo just put back. */
	void anUndoCancelsThePingItRequested();

	void anEmptyIoSetupAddsNoUndoStep();

	void settingHardwareOutputToItsCurrentRouteAddsNoUndoStep();

	/*! The undo calls the ping off, but a period that had already read the request can still
	 *  move the ping on afterwards: the ping comes back and the answer it hears lands a
	 *  measured latency in the project the undo just put back. The ping's state machine must
	 *  be a compare-and-swap, so a cancel wins against a move that is already on its way.
	 *
	 *  The two halves of the race are driven one after the other, without a thread and
	 *  without a clock: the period reads the state, the interface thread cancels, the period
	 *  makes its move. */
	void aCancelledPingIsNotRevivedByAPeriodThatHadReadTheRequest();

	/*! A device reset changes the sample rate under a ping that was requested at the old one.
	 *  The request is a click waiting for the next period; that period runs at the new rate, and
	 *  a click sent for a loop measured at the old rate is noise into the new device. The request
	 *  must be dropped, and no click may reach the send. The same period at the rate the device
	 *  now runs at still clicks, so the drop is only the reset. */
	void aDeviceResetDropsAPingRequestedAtTheOldRate();

	/*! A device REPLACEMENT that keeps the sample rate: nothing in the period can tell the loop it
	 *  is measuring apart from the one the old device had, so the swap itself has to call the pings
	 *  off. A request that had not been claimed yet must be dropped before its click goes out, and
	 *  the next period must send the channel's own block - not a click, not a blanked period. */
	void aDeviceReplacementCancelsARequestedPing();

	/*! The same replacement with a ping already waiting for its answer: the answer arrives after the
	 *  swap (staged above the threshold) and must not be published as a measurement of the device
	 *  that is gone. */
	void aDeviceReplacementCancelsAWaitingPing();

	void everythingSurvivesASaveAndLoad();

	void nonFiniteCueSettingsSanitizeToDefaults();

	/*! The other half of that rule, at the command (cluster new-p22-19): 'level < 0 || level > 2' is
	 *  false for NaN, so a NaN level or pan passed mixer.cue_send / cue_master's guard and landed in
	 *  the cue mix the project saves, where it contaminates the cue's output. A value that is not a
	 *  finite number inside its range is refused, never stored or clamped. */
	void nonFiniteCueFieldsAreRefused();

	/*! A saved route that does not parse leaves the default in force (cluster new-p14-120-port):
	 *  a hand-edited project can carry output="3/5" (a pair that is not two consecutive channels),
	 *  and the master must not be silenced by it - it keeps its default route, the outputs 1/2.
	 *  An explicit "none" does parse: it is the user's own route nowhere, and it stays. */
	void malformedOutputKeepsTheDefaultRoute();

	void malformedDuplicateCueOutputKeepsItsPreviousDefaultSemantics();

	void channelCueLoadsRequireExplicitIndices();

	void cueMasterLoadsRequireExplicitIndices();

	void malformedPrefaderKeepsItsDefault();

	void malformedListenKeepsItsDefault();

	/*! Cluster new-p8-78: an input route is reported (stereo_bus, available true) only
	 *  when the running device actually feeds the engine's stereo input bus. With no
	 *  capture path publishing, a bus that has delivered no frames since the device
	 *  start - every backend that never pushes input, and the Dummy with its loopback
	 *  off - must answer no_capture / available false; once frames have been pushed
	 *  and rendered (the Dummy loopback's path), it is stereo_bus / available true
	 *  again. An open capture device still answers ok. Round 2: the same for a capture
	 *  that opened and fed, then failed unrecoverably (AudioAlsa's markCaptureFailed):
	 *  the return must go back to no_capture / available false, and recover once the
	 *  backend publishes the closure and the bus is fed again. */
	void anInputReturnIsAvailableOnlyWhenTheStereoBusIsFed();

private:
	//! What everythingSurvivesASaveAndLoad routed, read back after the load.
	static void verifyLoaded(Mixer& mixer)
	{
		const ChannelHardwareIo& io = mixer.mixerChannel(2)->m_hardwareIo;
		QVERIFY(io.outputSet && io.output == (audioio::Destination{4, 2}));
		QVERIFY(std::abs(io.cues[1].level - 0.7f) < 1e-6f && std::abs(io.cues[1].pan - 0.25f) < 1e-6f && !io.cues[1].preFader);
		const hardwareio::CueMaster& cue = hardwareio::cueMaster(1);
		QCOMPARE(cue.name, QStringLiteral("Drummer"));
		QVERIFY(cue.output == (audioio::Destination{6, 2}) && std::abs(cue.level - 0.8f) < 1e-6f && !cue.followListen);
		QVERIFY(hardwareio::listenToCue());
		const HardwareInsert::Settings insert = io.insert.settings();
		QVERIFY(insert.enabled && insert.send == (audioio::Destination{8, 2}) && insert.ret == (audioio::Destination{2, 1}));
		QVERIFY(std::abs(insert.mix - 0.5f) < 1e-6f && insert.latencyOverride == 123);
	}
};

#include "HardwareIoTestParts1.h"
#include "HardwareIoTestParts2.h"
#include "HardwareIoTestRouting.h"
#include "HardwareIoTestParts3.h"

QTEST_MAIN(HardwareIoTest)
#include "HardwareIoTest.moc"
