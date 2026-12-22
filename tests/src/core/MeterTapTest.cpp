/*
 * MeterTapTest.cpp - the LIVE loudness tap's contract: what an armed tap reads,
 *                    what a disarmed one reads, that a loud signal reads
 *                    proportionally higher, that silence reads the sentinel, and
 *                    that feeding a buffer through the tap does not change one
 *                    byte of it.
 *
 * Feature row 24 of docs/FEATURE-LIST-0.3.0.md ("LUFS / loudness metering"):
 * this is the registered proof of the LIVE half of the `meter.*` group
 * (include/MasterLoudnessTap.h, src/core/MasterLoudnessTap.cpp, which
 * AudioEngine feeds the master mix to). The offline half's proof is the
 * registered ctest ControlMeterCommands (tests/control-meter-commands.py),
 * which drives meter.get_state / meter.arm / meter.measure_file over
 * --control-socket; the byte-identity of a RENDER with the tap armed is also
 * asserted there, at the file level.
 *
 * THE THREE NEGATIVE CONTROLS this file carries, because a meter that is fed
 * nothing and a meter that is fed silence are indistinguishable from the
 * outside and both read plausibly if the code is wrong:
 *
 *   1. SILENCE READS THE SENTINEL. A tap fed digital silence reports
 *      -infinity (LufsMeter::MinusInfinity) for every value, never a number -
 *      and a DISARMED tap does too, because it is fed nothing at all. The
 *      command surface renders that as JSON null.
 *   2. A LOUDER SIGNAL READS PROPORTIONALLY HIGHER. 10 dB more input is
 *      10 LU more output, inside the ±0.1 LU the EBU compliance suite uses; a
 *      component that reports a constant, or one that is fed the wrong signal,
 *      cannot pass this.
 *   3. THE TAP IS PASSIVE. A buffer hashed BEFORE it is fed through an armed
 *      tap and hashed AFTER is bit-identical, so the samples that reach the
 *      device are the samples that were measured. This is the same claim the
 *      render path's tap makes (docs/LUFS-WIRING.md section 4.3) one level
 *      down, where the taps live.
 *
 * Plus the two realtime-rule assertions the tree's gold standard uses: feeding
 * 64 blocks through an armed tap allocates NOTHING (AllocationProbe), and a
 * disarmed tap measurers nothing at all (its counters do not move), which is
 * what makes "an unarmed engine renders exactly as before" true at this seam.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "MasterLoudnessTap.h"

#include "LufsMeter.h"

#include <QtTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "AllocationProbe.h"

using lmms::LufsMeter;
using lmms::MasterLoudnessTap;
using lmms::SampleFrame;
using lmms::sample_t;
using lmms::setMasterLoudnessTapNextQuietWaitResultForTesting;
using lmms::setMasterLoudnessTapSnapshotHookForTesting;

namespace
{

constexpr int SampleRate = 48000;
constexpr double Pi = 3.14159265358979323846;
//! EBU Tech 3341 case 1 and case 2 levels, in dB below full scale.
constexpr double Case1Dbfs = -23.0;
constexpr double Case2Dbfs = -33.0;
//! The tolerance the EBU compliance suite uses, in LU.
constexpr double ToleranceLu = 0.1;

//! A 1 kHz sine in both channels, each channel's peak \a peakDbfs below full
//! scale: the EBU Tech 3341 test signal the meter's own compliance vectors use,
//! so a reading here is comparable with LufsMeterTest's.
std::vector<SampleFrame> makeSine(double peakDbfs, double seconds)
{
	const double amplitude = std::pow(10.0, peakDbfs / 20.0);
	const auto frames = static_cast<std::size_t>(seconds * SampleRate);
	std::vector<SampleFrame> buffer(frames);
	for (std::size_t i = 0; i < frames; ++i)
	{
		const auto value = static_cast<sample_t>(
			amplitude * std::sin(2.0 * Pi * 1000.0 * static_cast<double>(i) / SampleRate));
		buffer[i] = SampleFrame(value, value);
	}
	return buffer;
}

std::vector<SampleFrame> makeSilence(double seconds)
{
	return std::vector<SampleFrame>(static_cast<std::size_t>(seconds * SampleRate));
}

//! A FNV-1a hash of the buffer's bytes. What matters is that it is computed from
//! the memory itself: two hashes that agree mean not one sample moved. `feed()`
//! takes `const SampleFrame*`, so this is the assertion that the const is real.
std::uint64_t hashFrames(const std::vector<SampleFrame>& frames)
{
	std::uint64_t hash = 1469598103934665603ull;
	const auto* bytes = reinterpret_cast<const unsigned char*>(frames.data());
	const std::size_t size = frames.size() * sizeof(SampleFrame);
	for (std::size_t i = 0; i < size; ++i)
	{
		hash ^= bytes[i];
		hash *= 1099511628211ull;
	}
	return hash;
}

template <typename Tap>
constexpr bool HasSignedFrameCountFeed = requires
{
	static_cast<void (Tap::*)(const SampleFrame*, int) noexcept>(&Tap::template feed<int>);
};

template <typename Tap>
bool rearmReportsQuietTimeout(Tap& tap)
{
	if constexpr (std::is_same_v<decltype(tap.setEnabled(true)), bool>)
	{
		return !tap.setEnabled(true);
	}
	tap.setEnabled(true);
	return false;
}

template <typename Tap>
bool disableReportsQuietTimeout(Tap& tap)
{
	if constexpr (std::is_same_v<decltype(tap.setEnabled(false)), bool>)
	{
		return !tap.setEnabled(false);
	}
	tap.setEnabled(false);
	return false;
}

//! Feeds \a buffer in one-block-per-call slices of \a blockFrames, the shape the
//! engine's renderStageMix() calls in.
void feedInBlocks(MasterLoudnessTap& tap, const std::vector<SampleFrame>& buffer, int blockFrames)
{
	for (std::size_t i = 0; i < buffer.size(); i += static_cast<std::size_t>(blockFrames))
	{
		const auto count = static_cast<lmms::f_cnt_t>(
			std::min<std::size_t>(blockFrames, buffer.size() - i));
		tap.feed(buffer.data() + i, count);
	}
}

//! The tap's published loudness snapshot against a stand-alone meter fed the same
//! blocks: every value the tap shows must be what the meter itself reads.
bool snapshotMatchesMeter(const MasterLoudnessTap::Snapshot& shown, const LufsMeter& meter)
{
	const LufsMeter::Reading expected = meter.read();
	return shown.integratedLufs == expected.integratedLufs
		&& shown.momentaryLufs == expected.momentaryLufs
		&& shown.shortTermLufs == expected.shortTermLufs
		&& shown.truePeakDbtp == expected.truePeakDbtp
		&& shown.loudnessRangeLu == meter.loudnessRangeLu()
		&& shown.peakToLoudnessRatioDb == meter.peakToLoudnessRatioDb();
}

//! cluster new-p9-268: seam state for the snapshot-interleave tests below. The hook runs
//! once, inside snapshot() between the counter reads and the loudness reads, so the
//! interleaving it simulates is exact: a whole reset (or feed) lands between the two
//! halves of one snapshot. No thread, no sleep, no wall clock.
MasterLoudnessTap* g_snapshotHookTap = nullptr;
const SampleFrame* g_snapshotHookFrames = nullptr;
lmms::f_cnt_t g_snapshotHookFrameCount = 0;
bool g_snapshotHookFeed = false;
std::atomic<bool> g_snapshotHookArmed{false};
std::atomic<int> g_snapshotHookFires{0};

void runSnapshotHookInterleave()
{
	if (!g_snapshotHookArmed.exchange(false, std::memory_order_acq_rel)) { return; }
	g_snapshotHookFires.fetch_add(1, std::memory_order_relaxed);
	if (g_snapshotHookFeed)
	{
		g_snapshotHookTap->feed(g_snapshotHookFrames, g_snapshotHookFrameCount);
	}
	else
	{
		g_snapshotHookTap->reset();
	}
}

void armSnapshotHook(MasterLoudnessTap& tap, bool feed, const SampleFrame* frames, lmms::f_cnt_t frameCount)
{
	g_snapshotHookTap = &tap;
	g_snapshotHookFeed = feed;
	g_snapshotHookFrames = frames;
	g_snapshotHookFrameCount = frameCount;
	g_snapshotHookFires.store(0, std::memory_order_relaxed);
	g_snapshotHookArmed.store(true, std::memory_order_relaxed);
	setMasterLoudnessTapSnapshotHookForTesting(&runSnapshotHookInterleave);
}

void disarmSnapshotHook()
{
	g_snapshotHookArmed.store(false, std::memory_order_relaxed);
	setMasterLoudnessTapSnapshotHookForTesting(nullptr);
}

bool snapshotCountersEqual(const MasterLoudnessTap::Snapshot& a, const MasterLoudnessTap::Snapshot& b)
{
	return a.enabled == b.enabled && a.sampleRate == b.sampleRate && a.channels == b.channels
		&& a.blocksFed == b.blocksFed && a.framesFed == b.framesFed;
}

bool snapshotReadingsEqual(const MasterLoudnessTap::Snapshot& a, const MasterLoudnessTap::Snapshot& b)
{
	return a.integratedLufs == b.integratedLufs && a.momentaryLufs == b.momentaryLufs
		&& a.shortTermLufs == b.shortTermLufs && a.shortTermMaxLufs == b.shortTermMaxLufs
		&& a.truePeakDbtp == b.truePeakDbtp && a.loudnessRangeLu == b.loudnessRangeLu
		&& a.peakToLoudnessRatioDb == b.peakToLoudnessRatioDb && a.samplePeak == b.samplePeak;
}

bool snapshotsEqual(const MasterLoudnessTap::Snapshot& a, const MasterLoudnessTap::Snapshot& b)
{
	return snapshotCountersEqual(a, b) && snapshotReadingsEqual(a, b);
}

} // namespace

class MeterTapTest : public QObject
{
	Q_OBJECT

private slots:
	//! A tap that has never been armed measures nothing, and says so with the
	//! sentinel rather than with a number: this is the "off by default" half of
	//! the contract, and it is what makes an unarmed engine's audio path a
	//! single relaxed atomic load.
	void aDisarmedTapMeasuresNothing()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		QVERIFY(!tap.enabled());

		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 1.0);
		feedInBlocks(tap, signal, 256);

		const MasterLoudnessTap::Snapshot after = tap.snapshot();
		QCOMPARE(after.blocksFed, 0ull);
		QCOMPARE(after.framesFed, 0ull);
		QCOMPARE(after.integratedLufs, LufsMeter::MinusInfinity);
		QCOMPARE(after.truePeakDbtp, LufsMeter::MinusInfinity);
	}

	//! Q050-100: the sample peak is published even while the loudness meter is
	//! disarmed - a peak watch must hear the master before anyone arms the LUFS tap -
	//! while the loudness counters still do not move.
	void aDisarmedTapStillPublishesTheSamplePeak()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		QVERIFY(!tap.enabled());
		const std::vector<SampleFrame> signal = makeSine(-6.0, 0.1);
		tap.feed(signal.data(), static_cast<lmms::f_cnt_t>(signal.size()));
		const MasterLoudnessTap::Snapshot reading = tap.snapshot();
		QVERIFY2(reading.samplePeak > 0.4f && reading.samplePeak < 0.6f, qPrintable(QString::number(reading.samplePeak)));
		QCOMPARE(reading.blocksFed, 0ull);
		QCOMPARE(reading.integratedLufs, LufsMeter::MinusInfinity);
	}

	//! Q050-100: the peak watch CONSUMES the sample peak, so a quiet period lets its latch
	//! fall and the next loud one can cross again. A held maximum would stay high forever.
	void takingTheSamplePeakLetsTheWatchReArm()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		const std::vector<SampleFrame> loud = makeSine(-6.0, 0.1);
		tap.feed(loud.data(), static_cast<lmms::f_cnt_t>(loud.size()));
		QVERIFY(tap.takeSamplePeak() > 0.4f);
		QCOMPARE(tap.takeSamplePeak(), 0.f);  // a second read has nothing new
		const std::vector<SampleFrame> quiet = makeSine(-60.0, 0.1);
		tap.feed(quiet.data(), static_cast<lmms::f_cnt_t>(quiet.size()));
		QVERIFY(tap.takeSamplePeak() < 0.01f);  // below the threshold: the latch can fall
		tap.feed(loud.data(), static_cast<lmms::f_cnt_t>(loud.size()));
		QVERIFY(tap.takeSamplePeak() > 0.4f);  // and a later loud period crosses again
	}

	//! Signed frame counts must be checked before conversion to f_cnt_t, which
	//! is unsigned. A negative value must not enter LufsMeter or wrap into a huge
	//! feed; ordinary signed positive counts must still feed one frame.
	void negativeFrameCountsAreIgnoredBeforeUnsignedConversion()
	{
		QVERIFY(HasSignedFrameCountFeed<MasterLoudnessTap>);

		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		const SampleFrame frame{};
		tap.feed(&frame, 1);
		QCOMPARE(tap.snapshot().blocksFed, 1ull);
		QCOMPARE(tap.snapshot().framesFed, 1ull);

		const auto before = tap.snapshot();
		tap.feed(&frame, -1);
		tap.feed(&frame, 0);
		tap.feed(nullptr, 1);
		const auto after = tap.snapshot();
		QCOMPARE(after.blocksFed, before.blocksFed);
		QCOMPARE(after.framesFed, before.framesFed);
	}

	//! A timed-out re-arm reports failure and preserves both the prior enabled
	//! state and the measurement, whether the tap was armed or disarmed before it.
	void timedOutRearmRestoresPriorStateAndMeasurement()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		const SampleFrame frame(sample_t{0.25}, sample_t{0.25});
		tap.setEnabled(true);
		tap.feed(&frame, 1);
		tap.setEnabled(false);
		const auto beforeDisabledRearm = tap.snapshot();
		QVERIFY(!beforeDisabledRearm.enabled);

		setMasterLoudnessTapNextQuietWaitResultForTesting(false);
		const bool disabledRearmFailed = rearmReportsQuietTimeout(tap);
		const auto afterDisabledRearm = tap.snapshot();
		QVERIFY(!afterDisabledRearm.enabled);
		QVERIFY(disabledRearmFailed);
		QCOMPARE(afterDisabledRearm.blocksFed, beforeDisabledRearm.blocksFed);
		QCOMPARE(afterDisabledRearm.framesFed, beforeDisabledRearm.framesFed);

		tap.setEnabled(true);
		tap.feed(&frame, 1);
		const auto beforeEnabledRearm = tap.snapshot();
		setMasterLoudnessTapNextQuietWaitResultForTesting(false);
		const bool enabledRearmFailed = rearmReportsQuietTimeout(tap);
		QVERIFY(tap.enabled());
		QVERIFY(enabledRearmFailed);
		const auto afterEnabledRearm = tap.snapshot();
		QCOMPARE(afterEnabledRearm.blocksFed, beforeEnabledRearm.blocksFed);
		QCOMPARE(afterEnabledRearm.framesFed, beforeEnabledRearm.framesFed);
	}

	//! A failed disarm wait is visible to the caller, so it cannot treat the
	//! returned snapshot as final while an earlier feed may still publish.
	void timedOutDisableReportsThatTheSnapshotMayChange()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		const SampleFrame frame(sample_t{0.25}, sample_t{0.25});
		tap.setEnabled(true);
		tap.feed(&frame, 1);
		const auto before = tap.snapshot();

		setMasterLoudnessTapNextQuietWaitResultForTesting(false);
		QVERIFY(disableReportsQuietTimeout(tap));
		QVERIFY(tap.enabled());
		const auto after = tap.snapshot();
		QCOMPARE(after.blocksFed, before.blocksFed);
		QCOMPARE(after.framesFed, before.framesFed);
	}

	//! NEGATIVE CONTROL 1: digital silence is not a plausible number. The meter
	//! gates everything below -70 LUFS, so nothing survives to be averaged and
	//! every value stays at the sentinel - including the true peak, which is
	//! measured from the samples themselves.
	void silenceReadsTheSentinel()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		QVERIFY(tap.enabled());

		const std::vector<SampleFrame> silence = makeSilence(5.0);
		feedInBlocks(tap, silence, 512);

		const MasterLoudnessTap::Snapshot reading = tap.snapshot();
		QVERIFY(reading.blocksFed > 0);
		QCOMPARE(reading.integratedLufs, LufsMeter::MinusInfinity);
		QCOMPARE(reading.momentaryLufs, LufsMeter::MinusInfinity);
		QCOMPARE(reading.shortTermLufs, LufsMeter::MinusInfinity);
		QCOMPARE(reading.shortTermMaxLufs, LufsMeter::MinusInfinity);
		QCOMPARE(reading.truePeakDbtp, LufsMeter::MinusInfinity);
	}

	//! The armed tap reads the level it was fed, and fills its windows in the
	//! documented order (short-term needs 3 s, and its worst case - the value a
	//! delivery spec asks for - is what shortTermMaxLufs reports).
	void anArmedTapReadsTheLevelItWasFed()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);

		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 5.0);
		feedInBlocks(tap, signal, 512);

		const MasterLoudnessTap::Snapshot reading = tap.snapshot();
		QVERIFY(std::fabs(reading.integratedLufs - Case1Dbfs) <= ToleranceLu);
		QVERIFY(std::fabs(reading.shortTermLufs - Case1Dbfs) <= ToleranceLu);
		QVERIFY(std::fabs(reading.shortTermMaxLufs - Case1Dbfs) <= ToleranceLu);
		QVERIFY(reading.shortTermMaxLufs >= reading.shortTermLufs - 0.001f);
		// True peak of a sine whose samples sit at -23 dBFS: the 4x
		// interpolator may find up to ~0.08 dB more between the samples, never
		// less than the sample peak.
		QVERIFY(reading.truePeakDbtp >= Case1Dbfs - 0.01f);
		QVERIFY(reading.truePeakDbtp <= Case1Dbfs + 0.2f);
	}

	//! A live tap must not rescan the gating histograms on every audio period:
	//! the readings only change when a 100 ms sub-block closes, so a period that
	//! closed none has nothing to republish. 1 s fed in 256-frame periods is 188
	//! periods but only 10 closed sub-blocks, and each close costs at most three
	//! scans (integrated, loudness range, peak-to-loudness).
	void aLivePeriodThatClosesNoSubBlockDoesNotRescanTheHistograms()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 1.0);
		const int closedSubBlocks = static_cast<int>(signal.size()) / 4800;
		QCOMPARE(closedSubBlocks, 10);

		const std::uint64_t before = lmms::lufsMeterHistogramScansForTesting();
		feedInBlocks(tap, signal, 256);
		const std::uint64_t scans = lmms::lufsMeterHistogramScansForTesting() - before;

		QVERIFY2(scans <= 3u * static_cast<std::uint64_t>(closedSubBlocks),
			qPrintable(QString::number(scans)));
	}

	//! Publishing less often must not change what is published: after the same
	//! blocks, in awkward period sizes, the tap shows exactly the stand-alone
	//! meter's readings (the true peak moves every period, the rest per sub-block).
	void publishingOnlyOnSubBlocksShowsTheSameReadings()
	{
		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 4.0);
		for (const int period : {64, 256, 1000, 4800, 5000})
		{
			MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
			tap.setEnabled(true);
			LufsMeter meter(SampleRate, lmms::DEFAULT_CHANNELS);
			for (std::size_t i = 0; i < signal.size(); i += static_cast<std::size_t>(period))
			{
				const auto count = static_cast<lmms::f_cnt_t>(
					std::min<std::size_t>(period, signal.size() - i));
				tap.feed(signal.data() + i, count);
				meter.processBlock(signal.data() + i, count);
				QVERIFY2(snapshotMatchesMeter(tap.snapshot(), meter),
					qPrintable(QString("period %1 at frame %2").arg(period).arg(i)));
			}
		}
	}

	//! NEGATIVE CONTROL 2: 10 dB more input is 10 LU more output. Run as ONE
	//! test that measures both levels through the same object, so a tap that
	//! reported a constant, or that was never fed, fails on the difference - and
	//! RE-ARMING between the two measurements proves that arming discards the
	//! previous measurement, which is what keeps two pieces of material from
	//! being silently averaged into one reading (the failure this cost a real
	//! socket run: measured, not imagined).
	void aLouderSignalReadsProportionallyHigher()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		const std::vector<SampleFrame> loud = makeSine(Case1Dbfs, 5.0);
		feedInBlocks(tap, loud, 512);
		const MasterLoudnessTap::Snapshot loudReading = tap.snapshot();
		QVERIFY(std::fabs(loudReading.integratedLufs - Case1Dbfs) <= ToleranceLu);

		// RE-ARMING the already-armed tap: the fresh measurement must start from
		// the sentinel, not from the loud reading. (A no-op here would average
		// the two signals, and the separation below would come out near 2.6 LU
		// instead of 10 - the measured symptom that fixed this contract.)
		tap.setEnabled(true);
		const MasterLoudnessTap::Snapshot fresh = tap.snapshot();
		QCOMPARE(fresh.integratedLufs, LufsMeter::MinusInfinity);
		QCOMPARE(fresh.truePeakDbtp, LufsMeter::MinusInfinity);
		QCOMPARE(fresh.blocksFed, 0ull);

		const std::vector<SampleFrame> quiet = makeSine(Case2Dbfs, 5.0);
		feedInBlocks(tap, quiet, 512);
		const float quietReading = tap.snapshot().integratedLufs;

		QVERIFY(std::fabs(quietReading - Case2Dbfs) <= ToleranceLu);
		// The two signals are 10 dB apart by construction (EBU cases 1 and 2),
		// and loudness follows level one for one.
		QVERIFY(std::fabs((loudReading.integratedLufs - quietReading) - 10.0f) <= ToleranceLu);
	}

	//! NEGATIVE CONTROL 3: the tap is PASSIVE. The buffer's bytes are hashed,
	//! then fed through an armed tap (true peak and all), then hashed again: not
	//! one sample may differ. A tap that wrote to its input - a filter that
	//! processed in place, a normalisation, a metering that stored back - fails
	//! here, and that failure would be an audible change to every render.
	void feedingAnArmedTapDoesNotChangeOneByte()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);

		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 2.0);
		const std::uint64_t before = hashFrames(signal);
		feedInBlocks(tap, signal, 512);
		const std::uint64_t after = hashFrames(signal);

		QCOMPARE(after, before);
		// And the reading is live, so the passivity is not the passivity of a
		// tap that did nothing.
		QVERIFY(tap.snapshot().blocksFed > 0);
		QVERIFY(std::fabs(tap.snapshot().integratedLufs - Case1Dbfs) <= ToleranceLu);
	}

	//! The realtime rule (AGENTS.md rule 4): feeding an armed tap allocates
	//! nothing. The meter is constructed once with the tap, so there is no
	//! per-block allocation to hide behind a cache.
	void feedingAnArmedTapAllocatesNothing()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 1.0);

		lmms::test::tlCountAllocations = true;
		lmms::test::resetAllocationCount();
		tap.setEnabled(true);
		for (int block = 0; block < 64; ++block)
		{
			tap.feed(signal.data(), static_cast<lmms::f_cnt_t>(signal.size()));
			const MasterLoudnessTap::Snapshot reading = tap.snapshot();
			Q_UNUSED(reading);
		}
		const std::uint64_t allocations = lmms::test::tlAllocationCount;
		lmms::test::tlCountAllocations = false;

		QCOMPARE(allocations, 0ull);
	}

	//! Disarming stops the measurement without losing the reading, and the
	//! counters freeze where they were: a caller that disarms to stop measuring
	//! and then reads still sees the section it measured.
	void disarmingKeepsTheLastReadingAndStopsCounting()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 4.0);
		feedInBlocks(tap, signal, 512);
		const MasterLoudnessTap::Snapshot measured = tap.snapshot();

		tap.setEnabled(false);
		feedInBlocks(tap, signal, 512);
		const MasterLoudnessTap::Snapshot after = tap.snapshot();

		QVERIFY(!after.enabled);
		QCOMPARE(after.blocksFed, measured.blocksFed);
		QCOMPARE(after.framesFed, measured.framesFed);
		QCOMPARE(after.integratedLufs, measured.integratedLufs);
		QVERIFY(std::fabs(after.integratedLufs - Case1Dbfs) <= ToleranceLu);
	}

	//! reset() starts a new measurement while leaving the tap armed, and it says
	//! so (true) rather than silently keeping the old one. It is the third way
	//! to ask for a fresh window (re-arm, reset, or a fresh object), and the only
	//! one that does not change the armed flag.
	void resetStartsANewMeasurementWhileStayingArmed()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 4.0);
		feedInBlocks(tap, signal, 512);
		QVERIFY(std::fabs(tap.snapshot().integratedLufs - Case1Dbfs) <= ToleranceLu);

		QVERIFY(tap.reset());
		QVERIFY(tap.enabled());
		const MasterLoudnessTap::Snapshot fresh = tap.snapshot();
		QCOMPARE(fresh.blocksFed, 0ull);
		QCOMPARE(fresh.integratedLufs, LufsMeter::MinusInfinity);
	}

	//! cluster new-p9-268: a snapshot whose read straddles a reset must be wholly the
	//! pre-reset reading or wholly the post-reset one, never reset counters beside the
	//! old loudness. The seam runs the reset between the counter reads and the loudness
	//! reads of this very snapshot, so the overlap is exact rather than timed.
	void aSnapshotStraddlingAResetIsWhollyOldOrWhollyNew()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 2.0);
		feedInBlocks(tap, signal, 512);
		const MasterLoudnessTap::Snapshot before = tap.snapshot();
		QVERIFY(before.blocksFed > 0);
		QVERIFY(std::isfinite(before.integratedLufs));

		armSnapshotHook(tap, false, nullptr, 0);
		const MasterLoudnessTap::Snapshot during = tap.snapshot();
		disarmSnapshotHook();
		QCOMPARE(g_snapshotHookFires.load(std::memory_order_relaxed), 1);
		const MasterLoudnessTap::Snapshot after = tap.snapshot();
		QVERIFY(!snapshotsEqual(before, after));  // the two states really differ
		QVERIFY2(snapshotsEqual(during, before) || snapshotsEqual(during, after),
			qPrintable(QStringLiteral("mixed snapshot: blocks=%1 integrated=%2")
				.arg(during.blocksFed).arg(during.integratedLufs)));
	}

	//! cluster new-p9-268, sibling path: the same guarantee holds when a feed's publish
	//! (counters, then windowed loudness) lands between the two halves of a snapshot.
	void aSnapshotStraddlingAPublishIsWhollyOldOrWhollyNew()
	{
		MasterLoudnessTap tap(SampleRate, lmms::DEFAULT_CHANNELS);
		tap.setEnabled(true);
		const std::vector<SampleFrame> signal = makeSine(Case1Dbfs, 3.0);
		const std::size_t firstPart = static_cast<std::size_t>(2 * SampleRate);
		feedInBlocks(tap, std::vector<SampleFrame>(signal.begin(), signal.begin() + firstPart), 512);
		const MasterLoudnessTap::Snapshot before = tap.snapshot();
		QVERIFY(std::isfinite(before.integratedLufs));

		// The hooked publish must CHANGE the readings, or old counters beside new
		// readings would still equal the old snapshot by coincidence: a full-scale
		// 100 ms burst moves the momentary/integrated windows a steady tone cannot.
		const std::vector<SampleFrame> burst = makeSine(0.0, 0.1);
		armSnapshotHook(tap, true, burst.data(), static_cast<lmms::f_cnt_t>(burst.size()));
		const MasterLoudnessTap::Snapshot during = tap.snapshot();
		disarmSnapshotHook();
		QCOMPARE(g_snapshotHookFires.load(std::memory_order_relaxed), 1);
		const MasterLoudnessTap::Snapshot after = tap.snapshot();
		QVERIFY(!snapshotsEqual(before, after));  // the publish really changed the reading
		QVERIFY2(snapshotsEqual(during, before) || snapshotsEqual(during, after),
			qPrintable(QStringLiteral("mixed snapshot: blocks=%1 frames=%2 integrated=%3")
				.arg(during.blocksFed).arg(during.framesFed).arg(during.integratedLufs)));
	}

	//! The snapshot reports the rate and channel count the meter was built with,
	//! so a caller reading `null` can tell "the engine is at a rate I did not
	//! build the meter for" from "nothing has sounded yet".
	void theSnapshotReportsTheMetersOwnConfiguration()
	{
		MasterLoudnessTap tap(44100, lmms::DEFAULT_CHANNELS);
		const MasterLoudnessTap::Snapshot reading = tap.snapshot();
		QCOMPARE(static_cast<int>(reading.sampleRate), 44100);
		QCOMPARE(static_cast<int>(reading.channels), static_cast<int>(lmms::DEFAULT_CHANNELS));
		QVERIFY(!reading.enabled);
	}
};

QTEST_GUILESS_MAIN(MeterTapTest)
#include "MeterTapTest.moc"
