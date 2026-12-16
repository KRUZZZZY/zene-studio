/*
 * PdcMixerTest.cpp - plugin delay compensation (task #605)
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

//! Plugin delay compensation acceptance tests (task #605).
//!
//! The known-latency plugin is `LatentDelayEffect` (PhaseDMixerTestSupport.h):
//! a deterministic integer stereo delay that reports its latency through
//! `Effect::latencyFrames()`. Its `reportedLatencyFrames` knob lets the *same
//! DSP* under-report, which is exactly the pre-PDC situation and therefore the
//! causal control: the only difference between a cancelling render and a combed
//! render is whether the host knows the latency.
//!
//! Every measurement is printed as a flushed PDC_EVIDENCE line.

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "PhaseDMixerTestSupport.h"

#include "AudioBus.h"
#include "AudioBusHandle.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "DeviceOptions.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "LatencyCompensation.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "PlayHandle.h"
#include "Plugin.h"
#include "SampleFrame.h"

using namespace lmms;
using namespace partd;

namespace
{

//! Prime delay, deliberately not a multiple of any plausible block size.
constexpr int kLatency = 257;
constexpr int kPeriods = 14;

EffectChain* chainOf(Mixer* mixer, int channel)
{
	return &mixer->mixerChannel(channel)->m_fxChain;
}

//! Deterministic stereo signal indexed by absolute frame number.
float signalAt(int frame)
{
	return 0.5f * hashSignal(0x9e3779b9u + static_cast<std::uint32_t>(frame));
}

SampleFrame frameAt(int frame)
{
	return SampleFrame{signalAt(frame), signalAt(frame + 7919)};
}

void feedSignal(PeriodHarness& harness, int channel, int startFrame)
{
	for (f_cnt_t f = 0; f < harness.fpp(); ++f)
	{
		harness.in()[f] = frameAt(startFrame + static_cast<int>(f));
	}
	harness.feed(channel);
}

//! Feeds the deterministic signal into every channel in \p channels and renders
//! \p periods periods of the master output.
std::vector<SampleFrame> renderSignal(Mixer* mixer, const std::vector<int>& channels, int periods)
{
	PeriodHarness harness(mixer);
	std::vector<SampleFrame> out;
	out.reserve(static_cast<std::size_t>(periods) * harness.fpp());
	for (int p = 0; p < periods; ++p)
	{
		const int startFrame = p * static_cast<int>(harness.fpp());
		for (int channel : channels)
		{
			feedSignal(harness, channel, startFrame);
		}
		const std::vector<SampleFrame>& period = harness.render();
		out.insert(out.end(), period.begin(), period.end());
	}
	return out;
}

double rmsLinear(const std::vector<SampleFrame>& buf, int from, int to)
{
	double sum = 0.0;
	int frames = 0;
	for (int i = from; i < to; ++i)
	{
		sum += 0.5 * (static_cast<double>(buf[i][0]) * buf[i][0]
			+ static_cast<double>(buf[i][1]) * buf[i][1]);
		++frames;
	}
	return std::sqrt(sum / std::max(frames, 1));
}

double rmsDb(const std::vector<SampleFrame>& buf, int from, int to)
{
	return toDb(rmsLinear(buf, from, to));
}

//! RMS of (buf - gain * signal(i - shift)).
double residualRms(const std::vector<SampleFrame>& buf, int from, int to, int shift, double gain)
{
	double sum = 0.0;
	int frames = 0;
	for (int i = from; i < to; ++i)
	{
		const SampleFrame ref = frameAt(i - shift);
		const double dl = static_cast<double>(buf[i][0]) - gain * static_cast<double>(ref[0]);
		const double dr = static_cast<double>(buf[i][1]) - gain * static_cast<double>(ref[1]);
		sum += 0.5 * (dl * dl + dr * dr);
		++frames;
	}
	return std::sqrt(sum / std::max(frames, 1));
}

//! RMS of (buf - gain * signal(i - shift)) in dBFS.
double residualDb(const std::vector<SampleFrame>& buf, int from, int to, int shift, double gain)
{
	return toDb(residualRms(buf, from, to, shift, gain));
}

double signalRmsDb(int from, int to)
{
	double sum = 0.0;
	int frames = 0;
	for (int i = from; i < to; ++i)
	{
		const SampleFrame s = frameAt(i);
		sum += 0.5 * (static_cast<double>(s[0]) * s[0] + static_cast<double>(s[1]) * s[1]);
		++frames;
	}
	return toDb(std::sqrt(sum / std::max(frames, 1)));
}

//! Steady-state window: past the compensation pre-roll.
int windowStart()
{
	return kLatency + 3 * static_cast<int>(periodFrames());
}

//! Captures the one-shot PDC capacity diagnostic (B-1) while forwarding every
//! message to the previously installed handler, so test output is unchanged.
int g_pdcCapacityWarnings = 0;
QString g_lastPdcCapacityWarning;
QtMessageHandler g_previousMessageHandler = nullptr;

void capturePdcCapacityWarnings(QtMsgType type, const QMessageLogContext& context,
	const QString& message)
{
	if (type == QtWarningMsg && message.contains(QStringLiteral("PDC delay-line capacity")))
	{
		++g_pdcCapacityWarnings;
		g_lastPdcCapacityWarning = message;
	}
	if (g_previousMessageHandler != nullptr)
	{
		g_previousMessageHandler(type, context, message);
	}
}

//! Fills its buffer with the shared deterministic signal, one frame per
//! sample, so two handles render the same absolute signal (B-2).
class RampPlayHandle : public PlayHandle
{
public:
	RampPlayHandle() : PlayHandle{PlayHandle::Type::InstrumentPlayHandle, 0} {}

	void play(std::span<SampleFrame> buffer) override
	{
		for (f_cnt_t f = 0; f < buffer.size(); ++f)
		{
			buffer[f] = frameAt(m_pos++);
		}
	}

	bool isFinished() const override { return false; }
	bool isFromTrack(const Track*) const override { return false; }

private:
	int m_pos = 0;
};

//! One real period of a single handle feeding mixer channel 1: the optional ramp play handle, the
//! alignment pass, then the mixer's own start-of-period reset of the channel bus (zeroed samples,
//! every quiet flag set) before the handle mixes into it.
void renderChannelOnePeriod(Mixer* mixer, AudioBusHandle& handle, RampPlayHandle* ramp)
{
	if (ramp != nullptr) { ramp->doProcessing(); }
	mixer->prepareMasterMix();
	mixer->mixerChannel(1)->m_bus.silenceAllChannels();
	handle.doProcessing();
	AutomatableModel::incrementPeriodCounter();
}

bool anyNonZero(const SampleFrame* frames, f_cnt_t count)
{
	for (f_cnt_t f = 0; f < count; ++f)
	{
		if (frames[f][0] != 0.0f || frames[f][1] != 0.0f) { return true; }
	}
	return false;
}

} // namespace

class PdcMixerTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		initEngine();
		evidence("PDC_ENV sample_rate=%d frames_per_period=%d latency=%d periods=%d",
			static_cast<int>(Engine::audioEngine()->outputSampleRate()),
			static_cast<int>(periodFrames()), kLatency, kPeriods);
	}

	void cleanupTestCase()
	{
		destroyEngine();
	}

	//! Unit level: a zero delay must be an exact bypass (returns the caller's
	//! buffer and leaves it untouched), a nonzero delay must shift exactly.
	void latencyCompensationIsAnExactBypassAtZero()
	{
		LatencyCompensation line;
		line.init(periodFrames());
		QCOMPARE(line.delayFrames(), 0);

		std::vector<SampleFrame> buf(periodFrames());
		for (std::size_t i = 0; i < buf.size(); ++i)
		{
			buf[i] = frameAt(static_cast<int>(i));
		}
		const std::vector<SampleFrame> before = buf;

		const SampleFrame* out = line.process(buf.data(), buf.size());
		QVERIFY2(out == buf.data(), "a zero delay must return the caller's buffer");
		QVERIFY2(std::memcmp(buf.data(), before.data(), buf.size() * sizeof(SampleFrame)) == 0,
			"a zero delay must not modify the buffer");

		line.setDelayFrames(3);
		QCOMPARE(line.delayFrames(), 3);
		const SampleFrame* delayed = line.process(buf.data(), buf.size());
		QVERIFY2(delayed != buf.data(), "a nonzero delay must return the line's block");
		bool exact = true;
		for (std::size_t i = 0; i < buf.size(); ++i)
		{
			const std::size_t ref = (i + buf.size() - 3) % buf.size();
			if (delayed[i][0] != buf[ref][0] || delayed[i][1] != buf[ref][1])
			{
				exact = false;
				break;
			}
		}
		QVERIFY2(exact, "the delayed block is not an exact 3-frame shift of the input");
		evidence("PDC_LINE zero_delay_bypass=exact three_frame_shift=exact");
	}

	//! Acceptance (a) plus the causal control and the liveness control.
	void parallelNullCancelsOnlyWhenLatencyIsReported()
	{
		auto mixer = Engine::mixer();

		auto buildNull = [mixer](float wetGain, int reportedLatency) {
			mixer->clear();
			while (mixer->numChannels() < 3) { mixer->createChannel(); }
			// ch1 stays dry; ch2 runs the latent delay into a gain stage.
			EffectChain* chain = chainOf(mixer, 2);
			chain->appendEffect(new LatentDelayEffect(chain, kLatency, reportedLatency));
			chain->appendEffect(new FixedGainEffect(chain, wetGain, wetGain));
		};

		const int from = windowStart();
		const int to = kPeriods * static_cast<int>(periodFrames());
		const double dryDb = signalRmsDb(from, to);

		// Compensated null: dry + inverted wet must cancel.
		buildNull(-1.0f, kLatency);
		const auto cancelled = renderSignal(mixer, {1, 2}, kPeriods);
		const double cancelledDb = rmsDb(cancelled, from, to);

		// Liveness: the same graph in phase must render 2x the dry signal, so a
		// silent render cannot pass the null test.
		buildNull(1.0f, kLatency);
		const auto inPhase = renderSignal(mixer, {1, 2}, kPeriods);
		const double inPhaseDb = rmsDb(inPhase, from, to);
		const double inPhaseErrDb = residualDb(inPhase, from, to, kLatency, 2.0);

		// Causal control: identical DSP, latency not reported => no compensation.
		buildNull(-1.0f, 0);
		const auto combed = renderSignal(mixer, {1, 2}, kPeriods);
		const double combedDb = rmsDb(combed, from, to);

		evidence("PDC_NULL dry_dbfs=%.2f cancelled_dbfs=%.2f cancelled_rms=%.9g "
			"in_phase_dbfs=%.2f in_phase_err_vs_2x_dbfs=%.2f unreported_dbfs=%.2f latency=%d",
			dryDb, cancelledDb, rmsLinear(cancelled, from, to),
			inPhaseDb, inPhaseErrDb, combedDb, kLatency);

		QVERIFY2(dryDb > -20.0, "the test signal is silent");
		QVERIFY2(cancelledDb <= -60.0,
			qPrintable(QString("compensated parallel null only reached %1 dBFS")
				.arg(cancelledDb)));
		QVERIFY2(inPhaseDb >= dryDb + 4.0,
			"the in-phase render is not the constructive sum (liveness control)");
		QVERIFY2(inPhaseErrDb <= -60.0,
			qPrintable(QString("in-phase render deviates from 2x by %1 dB").arg(inPhaseErrDb)));
		QVERIFY2(combedDb >= -20.0,
			qPrintable(QString("unreported latency still cancelled (%1 dBFS); "
				"the null test is not sensitive to misalignment").arg(combedDb)));
		QVERIFY2(combedDb - std::max(cancelledDb, -240.0) >= 40.0,
			"the compensated render is not decisively better than the control");
	}

	//! Acceptance (b): a parallel bus containing a latent plugin stays
	//! phase-coherent instead of combing with the dry path.
	void parallelBusStaysPhaseCoherent()
	{
		auto mixer = Engine::mixer();

		auto buildBus = [mixer](int reportedLatency) {
			mixer->clear();
			while (mixer->numChannels() < 2) { mixer->createChannel(); }
			const int bus = mixer->createBusChannel();
			EffectChain* chain = chainOf(mixer, bus);
			chain->appendEffect(new LatentDelayEffect(chain, kLatency, reportedLatency));
			mixer->createChannelSend(1, bus, 1.0f);
		};

		const int from = windowStart();
		const int to = kPeriods * static_cast<int>(periodFrames());
		const double dryDb = signalRmsDb(from, to);

		buildBus(kLatency);
		QVERIFY2(mixer->channelSendModel(1, 2) != nullptr, "the bus send was not created");
		const auto coherent = renderSignal(mixer, {1}, kPeriods);
		const double coherentErrDb = residualDb(coherent, from, to, kLatency, 2.0);
		const double coherentDb = rmsDb(coherent, from, to);
		const int totalLatency = mixer->totalLatencyFrames();

		buildBus(0);
		const auto combed = renderSignal(mixer, {1}, kPeriods);
		const double combedErrDb = residualDb(combed, from, to, kLatency, 2.0);

		evidence("PDC_BUS dry_dbfs=%.2f coherent_dbfs=%.2f err_vs_2x_dbfs=%.2f "
			"err_vs_2x_rms=%.9g unreported_err_vs_2x_dbfs=%.2f total_latency_frames=%d",
			dryDb, coherentDb, coherentErrDb,
			residualRms(coherent, from, to, kLatency, 2.0),
			combedErrDb, totalLatency);

		QVERIFY2(totalLatency == kLatency,
			qPrintable(QString("reported total latency %1 != %2")
				.arg(totalLatency).arg(kLatency)));
		QVERIFY2(coherentDb >= dryDb + 4.0,
			"the bus render is not the constructive sum (liveness control)");
		QVERIFY2(coherentErrDb <= -60.0,
			qPrintable(QString("parallel bus deviates from the coherent sum by %1 dB")
				.arg(coherentErrDb)));
		QVERIFY2(combedErrDb - std::max(coherentErrDb, -240.0) >= 40.0,
			"the uncompensated bus render is not decisively worse");
	}

	//! Sidechain sends are mixer paths too: a PreFx tap on a latent sender must
	//! be delayed to the receiver's alignment point like any other input.
	void sidechainTapIsAlignedWithTheMainInput()
	{
		auto mixer = Engine::mixer();

		auto buildSidechain = [mixer](int reportedLatency, SidechainDiffProbe** probeOut) {
			mixer->clear();
			while (mixer->numChannels() < 4) { mixer->createChannel(); }
			EffectChain* sender = chainOf(mixer, 1);
			sender->appendEffect(new LatentDelayEffect(sender, kLatency, reportedLatency));
			auto* probe = new SidechainDiffProbe(chainOf(mixer, 3));
			chainOf(mixer, 3)->appendEffect(probe);
			mixer->createChannelSend(1, 3, 1.0f);
			mixer->createSidechainSend(1, 3, 1.0f, SidechainTapPoint::PreFx);
			*probeOut = probe;
		};

		SidechainDiffProbe* compensatedProbe = nullptr;
		buildSidechain(kLatency, &compensatedProbe);
		QVERIFY2(mixer->channelSendModel(1, 3) != nullptr, "the regular send was not created");
		QVERIFY2(mixer->channelSidechainSend(1, 3) != nullptr, "the sidechain send was not created");
		renderSignal(mixer, {1}, kPeriods);
		const double compensatedDb = toDb(compensatedProbe->rms());
		const double compensatedMax = compensatedProbe->maxAbs();
		const int compensatedBlocks = compensatedProbe->blocks();

		SidechainDiffProbe* controlProbe = nullptr;
		buildSidechain(0, &controlProbe);
		renderSignal(mixer, {1}, kPeriods);
		const double controlDb = toDb(controlProbe->rms());

		evidence("PDC_SIDECHAIN compensated_diff_dbfs=%.2f compensated_max_abs=%.6g "
			"probe_blocks=%d unreported_diff_dbfs=%.2f",
			compensatedDb, compensatedMax, compensatedBlocks, controlDb);

		QVERIFY2(compensatedBlocks > 0, "the probe never ran");
		QVERIFY2(compensatedDb <= -60.0,
			qPrintable(QString("sidechain/main input difference only reached %1 dBFS")
				.arg(compensatedDb)));
		QVERIFY2(controlDb >= -20.0,
			"the unreported control did not misalign the sidechain tap");
		QVERIFY2(controlDb - std::max(compensatedDb, -240.0) >= 40.0,
			"the compensated sidechain is not decisively better than the control");
	}

	//! Negative control: with no reported latency the graph must be
	//! bit-identical to the uncompensated mixer, and a bypassed effect must be
	//! bit-identical to no effect at all. A sensitivity render must differ.
	void zeroLatencyGraphIsBitIdentical()
	{
		auto mixer = Engine::mixer();

		auto build = [mixer](int mode) {
			mixer->clear();
			while (mixer->numChannels() < 3) { mixer->createChannel(); }
			EffectChain* chain1 = chainOf(mixer, 1);
			chain1->appendEffect(new FixedGainEffect(chain1, 0.5f, 0.5f));
			EffectChain* chain2 = chainOf(mixer, 2);
			if (mode > 0)
			{
				auto* latent = new LatentDelayEffect(chain2, kLatency);
				chain2->appendEffect(latent);
				if (mode == 1) { latent->setDontRun(true); }
			}
			chain2->appendEffect(new FixedGainEffect(chain2, 0.25f, 0.25f));
			mixer->createChannelSend(1, 2, 0.5f);
			mixer->createSidechainSend(1, 2, 1.0f, SidechainTapPoint::PostFader);
		};

		build(0);
		QVERIFY2(mixer->channelSendModel(1, 2) != nullptr, "the regular send was not created");
		QVERIFY2(mixer->channelSidechainSend(1, 2) != nullptr, "the sidechain send was not created");
		const auto noFx = renderSignal(mixer, {1, 2}, 6);
		const int latencyNoFx = mixer->totalLatencyFrames();

		build(1);
		const auto bypassed = renderSignal(mixer, {1, 2}, 6);
		const int latencyBypassed = mixer->totalLatencyFrames();

		build(2);
		const auto active = renderSignal(mixer, {1, 2}, 6);
		const int latencyActive = mixer->totalLatencyFrames();

		const double levelDb = rmsDb(noFx, 0, static_cast<int>(noFx.size()));
		const bool sameHash = sha256(noFx) == sha256(bypassed);
		const bool differsWhenActive = sha256(noFx) != sha256(active);

		evidence("PDC_NOOP total_latency_no_fx=%d total_latency_bypassed=%d "
			"total_latency_active=%d level_dbfs=%.2f bypass_bit_identical=%d "
			"active_differs=%d",
			latencyNoFx, latencyBypassed, latencyActive, levelDb,
			sameHash ? 1 : 0, differsWhenActive ? 1 : 0);

		QVERIFY2(levelDb > -20.0, "the reference graph is silent (vacuous control)");
		QVERIFY2(latencyNoFx == 0, "a zero-latency graph reported nonzero latency");
		QVERIFY2(latencyBypassed == 0, "a bypassed latent effect still contributed latency");
		QVERIFY2(latencyActive == kLatency, "the active latent effect was not reported");
		QVERIFY2(sameHash,
			"bypass vs no-FX is not bit-identical; the PDC path changed behaviour");
		QVERIFY2(differsWhenActive, "the sensitivity control did not differ");
	}

	//! B-1 (audit follow-up): a chain whose reported latency exceeds the
	//! delay-line capacity must be diagnosed once on the control thread, and
	//! the published total must be clamped to what the graph can actually
	//! apply. At the cap the acceptance behaviour is unchanged: the null still
	//! cancels to exact zero.
	//!
	//! cluster new-p8-167: the published total is the graph's LATENCY, not the
	//! alignment it can honour. The chain reports (and really is) `over`, so
	//! that path arrives at `over`; the clamped dry path arrives at the cap.
	//! The last path is `over`, and that is what the total publishes - the
	//! clamp shortens the applied DELAY, which no path's own latency follows.
	void latencyAboveTheCapIsClampedAndDiagnosed()
	{
		auto mixer = Engine::mixer();
		const int cap = LatencyCompensation::MaxFrames;
		const int over = cap + 116; // the audit probe's over-cap value
		const int periods = 72;
		const int from = over + 3 * static_cast<int>(periodFrames());
		const int to = periods * static_cast<int>(periodFrames());

		g_pdcCapacityWarnings = 0;
		g_lastPdcCapacityWarning.clear();
		g_previousMessageHandler = qInstallMessageHandler(capturePdcCapacityWarnings);

		auto buildNull = [mixer](int reportedLatency) {
			mixer->clear();
			while (mixer->numChannels() < 3) { mixer->createChannel(); }
			EffectChain* chain = chainOf(mixer, 2);
			chain->appendEffect(
				new LatentDelayEffect(chain, reportedLatency, reportedLatency));
			chain->appendEffect(new FixedGainEffect(chain, -1.0f, -1.0f));
		};

		// Above the cap: the graph cannot align, so the null must comb.
		buildNull(over);
		const int warningsAfterOverCap = g_pdcCapacityWarnings;
		const auto combed = renderSignal(mixer, {1, 2}, periods);
		const double combedDb = rmsDb(combed, from, to);
		const int totalOverCap = mixer->totalLatencyFrames();

		// At the cap: exact cancellation, as before the change.
		buildNull(cap);
		const auto cancelled = renderSignal(mixer, {1, 2}, periods);
		const double cancelledDb = rmsDb(cancelled, from, to);
		const int totalAtCap = mixer->totalLatencyFrames();

		const int warningsTotal = g_pdcCapacityWarnings;
		const QString warningText = g_lastPdcCapacityWarning;
		qInstallMessageHandler(g_previousMessageHandler);

		evidence("PDC_CAP cap=%d over=%d total_over_cap=%d combed_dbfs=%.2f "
			"total_at_cap=%d cancelled_at_cap_dbfs=%.2f cancelled_at_cap_rms=%.9g "
			"capacity_warnings=%d warnings_after_over_cap=%d",
			cap, over, totalOverCap, combedDb, totalAtCap, cancelledDb,
			rmsLinear(cancelled, from, to), warningsTotal, warningsAfterOverCap);

		QVERIFY2(totalOverCap == over,
			qPrintable(QString("published total %1 is not the last path (%2); the "
				"delay-line cap %3 reduces the applied delay, not the latency of a "
				"path that is already that late").arg(totalOverCap).arg(over).arg(cap)));
		QVERIFY2(combedDb >= -20.0,
			"the over-cap graph did not comb; the clamp is not real");
		QVERIFY2(warningsAfterOverCap == 1,
			qPrintable(QString("expected exactly one capacity diagnostic, got %1")
				.arg(warningsAfterOverCap)));
		QVERIFY2(warningText.contains(QStringLiteral("capacity exceeded")),
			"the diagnostic does not describe the capacity clamp");
		QVERIFY2(totalAtCap == cap,
			"a chain at the cap must publish the unclamped value");
		QVERIFY2(cancelledDb <= -60.0,
			qPrintable(QString("the at-cap null only reached %1 dBFS")
				.arg(cancelledDb)));
		QVERIFY2(warningsTotal == 1,
			"a chain at the cap must not emit a capacity diagnostic");
	}

	/*! BUG 7 (cluster new-p8-167): a clamped compensation delay makes a path
	 *  arrive EARLY; it does not shorten a path that is naturally that late.
	 *  ch2's chain reports - and really is - 116 frames past
	 *  LatencyCompensation::MaxFrames, so ch1's dry path cannot be delayed the
	 *  whole 16500 and lands at the cap instead: measured on the rendered
	 *  audio, the dry path arrives `cap` frames after its input and the latent
	 *  path `cap + 116`. The LAST path is the graph's latency, so that is what
	 *  Mixer::totalLatencyFrames() must publish: min(alignment, cap) understated
	 *  it by the clamped-away remainder, and this number is what a null test's
	 *  shift and a render's skip are set from. */
	void thePublishedTotalIsTheLastPathWhenADelayIsClamped()
	{
		auto mixer = Engine::mixer();
		const int cap = LatencyCompensation::MaxFrames;
		const int over = cap + 116;  // a hosted instrument may report past the lines
		const int fpp = static_cast<int>(periodFrames());
		const int periods = (over + 6 * fpp) / fpp + 1;
		const int from = over + 3 * fpp;
		const int to = periods * fpp;

		auto build = [mixer, over] {
			mixer->clear();
			while (mixer->numChannels() < 3) { mixer->createChannel(); }
			EffectChain* chain = chainOf(mixer, 2);
			chain->appendEffect(new LatentDelayEffect(chain, over, over));
		};

		// The late path: its own chain is as late as it reports, so it is the
		// alignment point itself and no compensation delay is asked of it.
		build();
		const auto latePath = renderSignal(mixer, {2}, periods);
		const double lateErrDb = residualDb(latePath, from, to, over, 1.0);
		const int total = mixer->totalLatencyFrames();

		// The early path: the dry channel asked for the whole alignment and the
		// delay line clamped it to its capacity.
		build();
		const auto earlyPath = renderSignal(mixer, {1}, periods);
		const double earlyErrDb = residualDb(earlyPath, from, to, cap, 1.0);

		evidence("PDC_CLAMP_TOTAL cap=%d over=%d total=%d late_path_vs_%d_dbfs=%.2f "
			"early_path_vs_%d_dbfs=%.2f periods=%d",
			cap, over, total, over, lateErrDb, cap, earlyErrDb, periods);

		QVERIFY2(lateErrDb <= -60.0,
			qPrintable(QString("the latent path does not arrive at its own %1 frames "
				"(residual %2 dBFS)").arg(over).arg(lateErrDb)));
		QVERIFY2(earlyErrDb <= -60.0,
			qPrintable(QString("the dry path is not clamped to the %1-frame capacity "
				"(residual at that shift %2 dBFS)").arg(cap).arg(earlyErrDb)));
		QVERIFY2(total == over,
			qPrintable(QString("the published total is %1 frames, but the last path "
				"arrives at %2: the clamp shortens the applied delay, not the graph's "
				"latency").arg(total).arg(over)));
	}

	/*! Luna cluster 4871: `delay_line_clamped` must mean WHAT IT SAYS - that a
	 *  compensation delay the graph asked for was clamped by the delay line.
	 *
	 *  It was derived from the TOTAL source-to-output latency
	 *  (`total >= LatencyCompensation::MaxFrames`), which is a different
	 *  quantity: Mixer::updateLatencyCompensation adds the master chain's own
	 *  always-applied latency ON TOP of the alignment point, and the alignment
	 *  point is reached by delaying the EARLIER paths. So a graph whose paths
	 *  are already aligned - every compensation delay is 0, nothing is clamped -
	 *  can still publish a total above the capacity purely from the master
	 *  chain's latency, and the report then claimed a clamp that never happened.
	 *
	 *  The case puts the over-cap latency on the MASTER's own chain and sends
	 *  nothing, so no delay line is asked for anything: `clamped` is false
	 *  inside the mixer, while the total is far past the cap.
	 */
	void theClampFlagFollowsTheCompensationDelaysNotTheTotalLatency()
	{
		ControlRegistry::setReady(true);
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 3) { mixer->createChannel(); }

		const int cap = LatencyCompensation::MaxFrames;
		EffectChain* master = chainOf(mixer, 0);
		// A small REAL delay with a reported latency far above the capacity:
		// the DSP stays cheap, only the number the host believes is over the cap.
		master->appendEffect(new LatentDelayEffect(master, kLatency, 2 * cap));

		// One real period: updateLatencyCompensation runs inside the mix.
		renderSignal(mixer, {1}, 2);

		const int total = mixer->totalLatencyFrames();
		QVERIFY2(total >= cap,
			qPrintable(QString("premise: the published total is %1, not above the "
				"capacity %2, so this case would be vacuous").arg(total).arg(cap)));

		const ControlResult report =
			ControlRegistry::instance()->invoke(QStringLiteral("pdc.report"), QJsonObject());
		QVERIFY2(report.ok, qPrintable(report.errorMessage));
		QCOMPARE(report.result.value(QStringLiteral("delay_line_capacity_frames")).toInt(), cap);
		QVERIFY2(!report.result.value(QStringLiteral("delay_line_clamped")).toBool(),
			qPrintable(QString("pdc.report claimed a delay-line clamp from a total "
				"latency of %1 frames, but nothing was clamped: the paths are aligned, "
				"so every compensation delay is 0 and the total is above the cap only "
				"because the master chain's own latency sits on top of the alignment "
				"point").arg(total)));

		evidence("PDC_CLAMPFLAG cap=%d total=%d delay_line_clamped=false", cap, total);
		ControlRegistry::setReady(false);
	}

	//! B-2 (audit follow-up): the direct track-input path
	//! (AudioBusHandle::doProcessing) must delay a track to the alignment point
	//! of the channel it feeds. Two handles feed one channel, one through a
	//! latent chain; the channel sum must be the coherent 2*x[n-N], not the
	//! combed x[n] + x[n-N]. The same DSP reporting 0 is the must-differ
	//! control (the pre-PDC situation).
	void handleInputPathIsCompensated()
	{
		auto mixer = Engine::mixer();
		const int from = windowStart();
		const int to = kPeriods * static_cast<int>(periodFrames());

		auto renderHandles = [mixer](int reportedLatency) {
			mixer->clear();
			while (mixer->numChannels() < 2) { mixer->createChannel(); }

			AudioBusHandle dry{QStringLiteral("pdc-handle-dry"), false};
			dry.setNextMixerChannel(1);
			AudioBusHandle latent{QStringLiteral("pdc-handle-latent"), true};
			latent.setNextMixerChannel(1);
			EffectChain* chain = latent.effects();
			chain->appendEffect(new LatentDelayEffect(chain, kLatency, reportedLatency));

			RampPlayHandle phDry;
			RampPlayHandle phLatent;
			dry.addPlayHandle(&phDry);
			latent.addPlayHandle(&phLatent);

			std::vector<SampleFrame> out;
			out.reserve(static_cast<std::size_t>(kPeriods) * periodFrames());
			for (int p = 0; p < kPeriods; ++p)
			{
				phDry.doProcessing();
				phLatent.doProcessing();
				// The real period order: alignment pass, then the handle
				// workers, then the channels.
				mixer->prepareMasterMix();
				SampleFrame* channel = mixer->mixerChannel(1)->m_buffer;
				for (f_cnt_t f = 0; f < periodFrames(); ++f)
				{
					channel[f] = SampleFrame{};
				}
				dry.doProcessing();
				latent.doProcessing();
				for (f_cnt_t f = 0; f < periodFrames(); ++f)
				{
					out.push_back(channel[f]);
				}
				AutomatableModel::incrementPeriodCounter();
			}

			dry.removePlayHandle(&phDry);
			latent.removePlayHandle(&phLatent);
			return out;
		};

		const auto compensated = renderHandles(kLatency);
		const int inputLatency = mixer->channelInputLatency(1);
		const double levelDb = rmsDb(compensated, from, to);
		const double alignedDb = residualDb(compensated, from, to, kLatency, 2.0);
		const double unshiftedDb = residualDb(compensated, from, to, 0, 1.0);

		const auto control = renderHandles(0);
		const double controlDb = residualDb(control, from, to, kLatency, 2.0);

		evidence("PDC_HANDLE latency=%d in_latency_ch1=%d level_dbfs=%.2f "
			"aligned_vs_2x_shifted_dbfs=%.2f aligned_rms=%.9g "
			"vs_unshifted_dbfs=%.2f control_vs_2x_shifted_dbfs=%.2f",
			kLatency, inputLatency, levelDb, alignedDb,
			residualRms(compensated, from, to, kLatency, 2.0),
			unshiftedDb, controlDb);

		QVERIFY2(inputLatency == kLatency,
			qPrintable(QString("channel input latency %1 != %2")
				.arg(inputLatency).arg(kLatency)));
		QVERIFY2(alignedDb <= -60.0,
			qPrintable(QString("the handle path only aligned to %1 dBFS")
				.arg(alignedDb)));
		QVERIFY2(controlDb >= -20.0,
			"the under-reporting control did not misalign the handle path");
		QVERIFY2(controlDb - std::max(alignedDb, -240.0) >= 40.0,
			"the compensated handle path is not decisively better than the control");
		QVERIFY2(sha256(compensated) != sha256(control),
			"the compensated and under-reported handle renders are identical");
	}

	//! Cluster new-p17-221: a track that plays and then goes silent keeps feeding its channel from the
	//! compensation delay line for `kLatency` more frames. AudioBusHandle::doProcessing only refreshed
	//! the bus quiet flags while m_bufferUsage was set (before compensation), so on the silent periods
	//! the delayed samples were mixed in under all-quiet flags and the channel's own effect (which
	//! reads the flags) treated the input as silence.
	void handleInputPathTailIsNotMarkedSilent()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 2) { mixer->createChannel(); }

		AudioBusHandle dry{QStringLiteral("pdc-tail-dry"), false};
		dry.setNextMixerChannel(1);
		AudioBusHandle latent{QStringLiteral("pdc-tail-latent"), true};
		latent.setNextMixerChannel(1);
		EffectChain* chain = latent.effects();
		chain->appendEffect(new LatentDelayEffect(chain, kLatency, kLatency));

		RampPlayHandle ph;
		dry.addPlayHandle(&ph);
		for (int p = 0; p < 4; ++p) { renderChannelOnePeriod(mixer, dry, &ph); }
		QCOMPARE(mixer->channelInputLatency(1), kLatency);

		// The play handle goes away: m_bufferUsage is false from here on, the delay line still holds audio.
		dry.removePlayHandle(&ph);
		renderChannelOnePeriod(mixer, dry, nullptr);

		MixerChannel* channel = mixer->mixerChannel(1);
		QVERIFY2(anyNonZero(channel->m_buffer, periodFrames()),
			"premise: the compensation delay line did not output its tail");
		const auto& quiet = channel->m_bus.quietChannels();
		QVERIFY2(!quiet[0] && !quiet[1],
			"delayed audio from the compensation line was mixed under all-quiet flags");
		evidence("PDC_TAIL quiet0=%d quiet1=%d", static_cast<int>(quiet[0]), static_cast<int>(quiet[1]));
	}

	//! C2 (mixer audit): on a compensated send the receive loop skips the
	//! quiet-bit merge, so the receiver keeps the all-quiet flags it was given
	//! at the start of the period even though the delayed block was just added.
	//! A sleeping effect on that channel reads those flags as "no input" and
	//! zeroes the bus, discarding the audio that was just correctly delayed and
	//! summed - a hard "no sound" bug.
	//!
	//! Topology from the audit: ch1 carries a latent chain that has not
	//! produced a sample yet (its reported latency still raises ch3's alignment
	//! point), ch2 is the dry source, both send to ch3, which runs a gain
	//! stage. Only ch2 is fed, and only ch3 sends to the master, so the master
	//! output is exactly ch3's bus.
	void compensatedSendKeepsTheReceiverAwake()
	{
		auto mixer = Engine::mixer();
		const int from = windowStart();
		const int to = kPeriods * static_cast<int>(periodFrames());

		mixer->clear();
		while (mixer->numChannels() < 4) { mixer->createChannel(); }
		EffectChain* latent = chainOf(mixer, 1);
		latent->appendEffect(new LatentDelayEffect(latent, kLatency));
		EffectChain* receiver = chainOf(mixer, 3);
		receiver->appendEffect(new FixedGainEffect(receiver, 1.0f, 1.0f));
		QVERIFY2(mixer->createChannelSend(1, 3, 1.0f) != nullptr, "the latent send was not created");
		QVERIFY2(mixer->createChannelSend(2, 3, 1.0f) != nullptr, "the dry send was not created");
		// Feed the master only through ch3: a direct dry send would mask the
		// receiver's own output.
		mixer->deleteChannelSend(1, 0);
		mixer->deleteChannelSend(2, 0);

		const auto rendered = renderSignal(mixer, {2}, kPeriods);
		// The alignment points are published by prepareMasterMix(), i.e. after
		// the first rendered period.
		const int receiverLatency = mixer->channelInputLatency(3);
		const int masterLatency = mixer->channelInputLatency(0);
		const double levelDb = rmsDb(rendered, from, to);
		const double renderedRms = rmsLinear(rendered, from, to);
		const double delayedResidualDb = residualDb(rendered, from, to, kLatency, 1.0);

		evidence("PDC_C2 latency=%d receiver_input_latency=%d master_input_latency=%d "
			"level_dbfs=%.2f rendered_rms=%.9g delayed_residual_dbfs=%.2f",
			kLatency, receiverLatency, masterLatency,
			levelDb, renderedRms, delayedResidualDb);

		QVERIFY2(renderedRms > 1.0e-9,
			"the receiver's bus rendered digital silence: the delayed audio was discarded");
		QCOMPARE(receiverLatency, kLatency);
		QCOMPARE(masterLatency, kLatency);
		QVERIFY2(levelDb > -20.0,
			"the receiver's bus is silent although a compensated send delivered audio");
		QVERIFY2(delayedResidualDb <= -60.0,
			qPrintable(QString("the receiver's bus deviates from the delayed dry signal by %1 dB")
				.arg(delayedResidualDb)));
	}

	//! A switched-off send delivers nothing (0.5.0 L08 / MX-047), so it must
	//! not raise the receiver's alignment point either. With ch1's 257-frame
	//! chain feeding ch3 through a send, ch3 aligns at 257 and the master
	//! follows; once that send is switched off, ch3 has only the zero-latency
	//! direct path left and its published alignment must return to 0 - while
	//! the master still hears ch3 through the same route, so the whole graph
	//! comes back undelayed.
	void disabledSendDoesNotRaiseAlignment()
	{
		auto mixer = Engine::mixer();

		mixer->clear();
		while (mixer->numChannels() < 4) { mixer->createChannel(); }
		EffectChain* latent = chainOf(mixer, 1);
		latent->appendEffect(new LatentDelayEffect(latent, kLatency));
		MixerRoute* compensated = mixer->createChannelSend(1, 3, 1.0f);
		QVERIFY2(compensated != nullptr, "the latent send was not created");
		QVERIFY2(mixer->createChannelSend(2, 3, 1.0f) != nullptr, "the dry send was not created");
		// Feed the master only through ch3, so the master's alignment is ch3's.
		mixer->deleteChannelSend(1, 0);
		mixer->deleteChannelSend(2, 0);

		renderSignal(mixer, {2}, 4);
		const int alignedReceiverLatency = mixer->channelInputLatency(3);
		const int alignedMasterLatency = mixer->channelInputLatency(0);

		compensated->enabledModel()->setValue(false);
		renderSignal(mixer, {2}, 4);
		const int offReceiverLatency = mixer->channelInputLatency(3);
		const int offMasterLatency = mixer->channelInputLatency(0);

		evidence("PDC_DISABLED_SEND latency=%d aligned_receiver=%d aligned_master=%d "
			"disabled_receiver=%d disabled_master=%d",
			kLatency, alignedReceiverLatency, alignedMasterLatency,
			offReceiverLatency, offMasterLatency);

		QCOMPARE(alignedReceiverLatency, kLatency);
		QCOMPARE(alignedMasterLatency, kLatency);
		QVERIFY2(offReceiverLatency == 0,
			qPrintable(QString("a send that was switched off still raises the receiver's "
				"alignment point to %1 frames").arg(offReceiverLatency)));
		QCOMPARE(offMasterLatency, 0);
	}

	//! C7 (mixer audit): a muted channel never runs doProcessing(), so the PDC
	//! advance of the incoming delay lines never happens and the rings freeze
	//! for the whole mute; on unmute the receiver replays pre-mute history - a
	//! burst of stale audio as long as the route's compensation.
	//!
	//! ch2 sends a constant signal to ch3 through a send compensated by
	//! kLatency frames (ch1's latent chain raises ch3's alignment point); ch3
	//! is muted for several periods and then unmuted. Only ch3 sends to the
	//! master, so the master output is exactly ch3's bus.
	void unmuteDoesNotReplayFrozenDelayHistory()
	{
		auto mixer = Engine::mixer();
		const f_cnt_t fpp = periodFrames();
		const float level = 0.25f;
		const int mutedPeriods = 4;

		mixer->clear();
		while (mixer->numChannels() < 4) { mixer->createChannel(); }
		EffectChain* latent = chainOf(mixer, 1);
		latent->appendEffect(new LatentDelayEffect(latent, kLatency));
		QVERIFY2(mixer->createChannelSend(1, 3, 1.0f) != nullptr, "the latent send was not created");
		QVERIFY2(mixer->createChannelSend(2, 3, 1.0f) != nullptr, "the dry send was not created");
		mixer->deleteChannelSend(1, 0);
		mixer->deleteChannelSend(2, 0);

		PeriodHarness harness(mixer);
		const auto feed = [&harness, fpp, level] {
			for (f_cnt_t f = 0; f < fpp; ++f)
			{
				harness.in()[f] = SampleFrame{level, level};
			}
			harness.feed(2);
		};
		const auto levelDb = [fpp](const std::vector<SampleFrame>& buf) {
			return toDb(meanAbs(buf, 0, static_cast<int>(fpp)));
		};
		const auto nonSilentFrames = [fpp](const std::vector<SampleFrame>& buf) {
			int count = 0;
			for (f_cnt_t f = 0; f < fpp; ++f)
			{
				if (std::fabs(buf[f][0]) > 1.0e-9f || std::fabs(buf[f][1]) > 1.0e-9f)
				{
					++count;
				}
			}
			return count;
		};

		std::vector<SampleFrame> preMute;
		for (int p = 0; p < 6; ++p)
		{
			feed();
			preMute = harness.render();
		}
		// Published by prepareMasterMix(); the ch2 -> ch3 send is compensated
		// by exactly the route's delay because ch3's alignment point is 257.
		const int receiverLatency = mixer->channelInputLatency(3);

		mixer->mixerChannel(3)->m_muteModel.setValue(true);
		std::vector<SampleFrame> lastMuted;
		for (int p = 0; p < mutedPeriods; ++p)
		{
			feed();
			lastMuted = harness.render();
		}

		mixer->mixerChannel(3)->m_muteModel.setValue(false);
		feed();
		const std::vector<SampleFrame> firstAfterUnmute = harness.render();
		feed();
		const std::vector<SampleFrame> secondAfterUnmute = harness.render();

		evidence("PDC_C7 latency=%d receiver_input_latency=%d muted_periods=%d "
			"pre_mute_dbfs=%.2f muted_dbfs=%.2f "
			"first_after_unmute_dbfs=%.2f stale_frames=%d second_after_unmute_dbfs=%.2f",
			kLatency, receiverLatency, mutedPeriods, levelDb(preMute), levelDb(lastMuted),
			levelDb(firstAfterUnmute), nonSilentFrames(firstAfterUnmute),
			levelDb(secondAfterUnmute));

		QCOMPARE(receiverLatency, kLatency);
		QVERIFY2(levelDb(preMute) > -20.0,
			"the pre-mute reference is silent; the compensated send never ran");
		QVERIFY2(levelDb(lastMuted) <= -120.0,
			"a muted receiver still contributed audio to the master");
		QVERIFY2(nonSilentFrames(firstAfterUnmute) == 0,
			qPrintable(QString("the first period after unmute replays %1 stale frames: the "
				"muted channel's delay rings were not advanced while muted")
				.arg(nonSilentFrames(firstAfterUnmute))));
		QVERIFY2(levelDb(secondAfterUnmute) > -20.0,
			"the compensated send did not resume after the mute");
	}

	//! Cluster new-p15-35-port: latency compensation undo and redo must refresh
	//! the chain's cached latency. An in-place device-state restore (what the
	//! ProjectJournal undo of a device-state checkpoint runs, and what a
	//! structural undo of a device edit drives through addUndoStep) goes
	//! through Effect::loadSettings, which restores the enabled flag and the
	//! device options (latency override) without announcing the change to the
	//! chain: the enabled model's load path reaches setInitValue, not
	//! setValue, so no dataChanged fires, and the options load has no signal
	//! at all. The chain's cached frames then describe the state BEFORE the
	//! undo, so the mixer's per-period PDC graph compensates against the
	//! wrong latency until something else happens to refresh it.
	//!
	//! The case drives the real journal: a checkpoint of the device is taken,
	//! the override is changed (through the same assignment applyOptions
	//! makes, plus its refresh), then undo and redo must each leave
	//! chain->latencyFrames() describing the device in front of them. The
	//! no-op control (the new value equals the old) pins that a refresh that
	//! changes nothing still reads the device's own latency.
	void latencyRefreshesOnDeviceStateUndoAndRedo()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 2) { mixer->createChannel(); }
		EffectChain* chain = chainOf(mixer, 1);
		auto* effect = new LatentDelayEffect(chain, kLatency);
		chain->appendEffect(effect);
		QCOMPARE(chain->latencyFrames(), kLatency);

		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const auto scopeGuard = qScopeGuard([journal] { journal->clearJournal(); });
		journal->clearJournal();
		journal->addJournalCheckPoint(effect);

		QCOMPARE(effect->compensatedLatencyFrames(), kLatency);
		effect->deviceOptions().latencyOverride = 64;
		chain->refreshLatency();
		QCOMPARE(chain->latencyFrames(), 64);

		journal->undo();
		QCOMPARE(effect->compensatedLatencyFrames(), kLatency);
		QCOMPARE(chain->latencyFrames(), kLatency);

		journal->redo();
		QCOMPARE(effect->compensatedLatencyFrames(), 64);
		QCOMPARE(chain->latencyFrames(), 64);

		journal->clearJournal();
		chain->removeEffect(effect);
		delete effect;
	}

	//! The bypass leg of the same defect: undoing a bypass restores the
	//! enabled flag in place. SetValue would announce it (Effect.cpp connects
	//! the model's dataChanged to refreshLatency); a load does not, because
	//! the attribute form lands in setInitValue. The chain must still follow.
	void latencyRefreshesOnBypassStateUndo()
	{
		auto mixer = Engine::mixer();
		mixer->clear();
		while (mixer->numChannels() < 2) { mixer->createChannel(); }
		EffectChain* chain = chainOf(mixer, 1);
		auto* effect = new LatentDelayEffect(chain, kLatency);
		chain->appendEffect(effect);
		QCOMPARE(chain->latencyFrames(), kLatency);

		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const auto scopeGuard = qScopeGuard([journal] { journal->clearJournal(); });
		journal->clearJournal();
		journal->addJournalCheckPoint(effect);

		effect->setEnabled(false);
		QCOMPARE(chain->latencyFrames(), 0);

		journal->undo();
		QVERIFY(effect->isEnabled());
		QCOMPARE(chain->latencyFrames(), kLatency);

		journal->redo();
		QVERIFY(!effect->isEnabled());
		QCOMPARE(chain->latencyFrames(), 0);

		journal->clearJournal();
		chain->removeEffect(effect);
		delete effect;
	}
};

QTEST_GUILESS_MAIN(PdcMixerTest)

#include "PdcMixerTest.moc"
