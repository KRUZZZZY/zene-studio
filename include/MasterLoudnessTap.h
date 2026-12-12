/*
 * MasterLoudnessTap.h - the PASSIVE loudness tap on the master output
 *                       (feature row 24, the live half).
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

#ifndef LMMS_MASTER_LOUDNESS_TAP_H
#define LMMS_MASTER_LOUDNESS_TAP_H

#include <atomic>
#include <cstdint>
#include <type_traits>

#include "LmmsTypes.h"
#include "LufsMeter.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms
{

/*! The LIVE loudness readout of the master mix: ITU-R BS.1770-4 / EBU R128
 *  integrated, momentary and short-term loudness plus true peak, measured from
 *  the audio periods the engine is producing right now.
 *
 *  WHAT THIS IS, AND WHAT IT IS NOT. Feature row 24 of
 *  docs/FEATURE-LIST-0.3.0.md boards a loudness METER; the measurement core
 *  (`LufsMeter`) and its offline consumer (`LoudnessReport`, which the render
 *  path feeds) were merged by earlier lanes, and what was missing was any way
 *  to observe the audio the engine is playing - the audit's "in the tree but not
 *  drivable through the socket" list. This class is that observation point and
 *  nothing else: it owns ONE `LufsMeter`, feeds it the master mix of every
 *  period, and publishes the four values as plain lock-free snapshots. It does
 *  not fork the DSP: the measurement is `LufsMeter::processBlock` and every
 *  number here comes out of `LufsMeter`'s own getters.
 *
 *  THE REALTIME CONTRACT (AGENTS.md rule 4). `feed()` is called from the audio
 *  thread, once per rendered period, and it
 *    - allocates nothing (the meter is fixed-size and was constructed once, off
 *      the audio path, at engine construction time),
 *    - locks nothing (every field it touches is a plain member or an atomic),
 *    - grows nothing (no queue, no history, no per-block record),
 *    - and only READS the frames it is given: `feed()` takes `const SampleFrame*`
 *      and hands the same pointer to a `const`-taking measurement, so the bytes
 *      that reach the device (or the render's file) are the bytes that were
 *      measured, unchanged. That is the passivity property the registered proof
 *      asserts (`tests/src/core/MeterTapTest.cpp`: a buffer hashed before and
 *      after being fed through an armed tap is bit-identical).
 *
 *  THE THREADING CONTRACT, stated precisely because a meter is exactly the kind
 *  of component where hand-waving is normal. The audio thread is the ONLY
 *  writer of the meter's state. It touches the meter only between the
 *  `m_inFlight` increment and decrement of one `feed()` call, and only while
 *  `enabled()` is true. A feed() that arrives while another feed is inside the meter is
 *  dropped before it touches the meter - one atomic exchange claims the meter, so the audio
 *  thread never waits on it - because two writers interleaving on the meter's plain state
 *  loses sub-blocks and can strand the short-term window at the sentinel. In production
 *  there is only the one writer, so this never refuses a legitimate period; it only ever
 *  refuses a second, contract-breaking writer. The control thread (arm/disarm/enable) never touches the
 *  meter while the tap is enabled: `setEnabled()` transitions through disabled
 *  and waits, bounded, for `m_inFlight` to fall to zero before it resets
 *  anything, so a period currently being measured completes against the meter
 *  object it started with - the object is never freed or replaced, only reset in
 *  place. The residual window is the one every lock-free audio hand-off has: a
 *  block whose `enabled()` read happened before the transition can still be
 *  counted. Its worst case is one period of samples landing in a measurement
 *  that was just reset; it cannot corrupt memory (the meter writes only its own
 *  fixed-size arrays), and it cannot change what is written to a file or a
 *  device (the tap reads).
 *
 *  READERS. `snapshot()` may be called from any thread at any time. The fields are
 *  published in batches - one feed's counters and windowed readings, or one whole
 *  clearMeasurement() - under a sequence counter (`m_publishSequence`, even while
 *  no batch is being written, odd inside one). snapshot() reads the sequence,
 *  takes the fields, and re-reads it; a changed or odd sequence means a batch landed
 *  between the two reads, so it retries and returns the whole batch on one side of
 *  it. A poll straddling a reset therefore never sees reset counters beside the old
 *  loudness (cluster new-p9-268). The writer side is two lock-free increments per
 *  batch - no allocation, lock, wait or log on the audio thread - and the two
 *  batch writers are mutually exclusive by the quiesce protocol above (a publish
 *  is inside m_inFlight; a clear waits for m_inFlight to reach zero first). The
 *  one field outside the batches is the sample peak: a disarmed feed updates it
 *  before the enabled check, and takeSamplePeak() consumes it, so it can be one
 *  period fresher than the rest - a single atomic, never torn, and by design.
 */
class LMMS_EXPORT MasterLoudnessTap
{
public:
	//! Everything the tap publishes, as one consistent-enough snapshot.
	//! The four loudness/peak values carry LufsMeter's sentinel
	//! (`LufsMeter::MinusInfinity`) while they have no value yet; the command
	//! surface renders that as JSON null rather than as a plausible number.
	struct Snapshot
	{
		bool enabled = false;
		sample_rate_t sampleRate = 48000;
		ch_cnt_t channels = DEFAULT_CHANNELS;
		//! Periods fed since the last reset(). Counted by the tap itself, so
		//! "is this tap actually being fed" is answerable from outside.
		std::uint64_t blocksFed = 0;
		std::uint64_t framesFed = 0;
		float integratedLufs = LufsMeter::MinusInfinity;
		float momentaryLufs = LufsMeter::MinusInfinity;
		float shortTermLufs = LufsMeter::MinusInfinity;
		//! Loudest short-term window since the last reset() (the meter itself
		//! only holds the current 3 s window; a report wants the worst case).
		float shortTermMaxLufs = LufsMeter::MinusInfinity;
		float truePeakDbtp = LufsMeter::MinusInfinity;
		//! Loudness range (LU) and peak-to-loudness ratio (dB) - the two
		//! DISTRIBUTION measures (EBU Tech 3342 / EBU R 128's crest reading).
		//! They answer a question LUFS-I and dBTP cannot: how much this
		//! programme's level moves.
		float loudnessRangeLu = LufsMeter::MinusInfinity;
		float peakToLoudnessRatioDb = LufsMeter::MinusInfinity;
		//! Q050-100: the sample peak (linear, absolute) of the master mix since the last
		//! reset() or takeSamplePeak(), measured even while the loudness meter is disarmed.
		//! This is the value a peak watch compares with its threshold; it is not the
		//! BS.1770 true peak above.
		float samplePeak = 0.f;
	};

	/*! @param sampleRate   The engine's PROCESSING rate, which is the rate of
	 *                      every period this tap is fed: the audio device
	 *                      resamples to its own rate on the way out, so the
	 *                      master mix is always at the engine's rate.
	 * @param channelCount  Channels per frame of the master mix (stereo in
	 *                      every configuration this build produces). */
	explicit MasterLoudnessTap(sample_rate_t sampleRate = 48000,
		ch_cnt_t channelCount = DEFAULT_CHANNELS);

	MasterLoudnessTap(const MasterLoudnessTap&) = delete;
	MasterLoudnessTap& operator=(const MasterLoudnessTap&) = delete;

	//! Whether the tap is currently being fed. Cheap; any thread.
	bool enabled() const noexcept { return m_enabled.load(std::memory_order_acquire); }
	sample_rate_t sampleRate() const noexcept { return m_meter.sampleRate(); }
	ch_cnt_t channelCount() const noexcept { return m_meter.channelCount(); }

	/*! Enables or disables the tap. CONTROL THREAD.
	 *
	 *  ENABLING STARTS A FRESH MEASUREMENT - every time, including a re-arm of an
	 *  already-armed tap: the accumulated integrated loudness, the short-term
	 *  maximum and the true peak of whatever was measured before are dropped, so
	 *  "arm, play the section, read" always reports THAT section. This is
	 *  deliberately not idempotent: an agent that measures two sections in a row
	 *  (arm, play A, read, arm, play B, read) must not get A's blocks averaged
	 *  into B's reading - a meter that silently mixes two pieces of material is
	 *  worse than one that makes the caller say when it starts. A caller that
	 *  wants the running measurement to continue simply does not re-arm it.
	 *
	 *  Disabling keeps the last reading readable - `snapshot()` still answers
	 *  with what was measured - so a caller can disarm and then read the result.
	 *  Returns false if the bounded quiet wait expires. Any failed state change
	 *  restores the prior enabled flag and leaves the measurement unreset; an
	 *  in-flight feed may still publish, so the snapshot is not final until a
	 *  later successful quiet wait.
	 *
	 *  Allocates nothing, and never replaces the meter object: the algorithm is
	 *  designed so the tap can be armed and disarmed while the transport is
	 *  running (the tap goes quiet for a bounded moment, its own fixed arrays are
	 *  zeroed, and it is let back in).
	 */
	bool setEnabled(bool enabled) noexcept;

	/*! Drops the accumulated measurement and starts a new one, keeping the
	 *  current enabled state. CONTROL THREAD. Returns false when the tap did not
	 *  go quiet within the bounded wait (in which case NOTHING was reset and the
	 *  caller can say so instead of reporting a fresh measurement), true
	 *  otherwise.
	 */
	bool reset() noexcept;

	/*! Feeds one period of the master mix. AUDIO THREAD. Reads \p frames only;
	 *  allocates nothing, locks nothing. A disabled tap still scans the period for the
	 *  Q050-100 sample peak (the peak watch must work before the loudness tap is armed);
	 *  the loudness meter itself does nothing while disabled.
	 */
	void feed(const SampleFrame* frames, f_cnt_t frameCount) noexcept;
	template <typename FrameCount>
	requires (std::is_integral_v<FrameCount> && std::is_signed_v<FrameCount>)
	void feed(const SampleFrame* frames, FrameCount frameCount) noexcept
	{
		if (frames == nullptr || frameCount <= 0) { return; }
		feed(frames, static_cast<f_cnt_t>(frameCount));
	}

	//! Snapshot of everything the tap knows. Any thread, any time.
	Snapshot snapshot() const noexcept;

	/*! Q050-100: read and clear the sample peak since the last call. The peak watch uses this,
	 *  so its latch can re-arm when the master falls below the threshold. `snapshot().samplePeak`
	 *  keeps the held maximum since reset for a one-off reading. Any thread; audio-safe (one
	 *  atomic exchange, no lock or allocation). */
	float takeSamplePeak() noexcept { return m_samplePeak.exchange(0.f, std::memory_order_relaxed); }

	//! The bound on how long reset()/setEnabled() wait for the audio thread to
	//! leave the tap before touching the meter, in milliseconds. Generous: one
	//! audio period is a few milliseconds at every supported buffer size.
	static constexpr int QuietWaitMs = 250;

private:
	//! Publishes the meter's four values (read on the audio thread) into the
	//! atomics a reader sees. AUDIO THREAD.
	void publish() noexcept;
	//! The part of publish() that reads the meter's gating histograms; run only
	//! when a 100 ms sub-block has closed since the last call. AUDIO THREAD.
	void publishWindowedReadings() noexcept;
	//! Waits, bounded by QuietWaitMs, for the audio thread to leave the tap.
	//! CONTROL THREAD (never the audio thread). Returns false on timeout.
	bool waitForQuiet() noexcept;
	//! Drops every measurement: the meter's own state and every published value.
	//! CONTROL THREAD, and only with the tap quiet - both callers wait first.
	void clearMeasurement() noexcept;

	//! The one measurement core (constructed with the engine's rate and channel
	//! count; never replaced, so a feed in flight always completes against a
	//! live object).
	LufsMeter m_meter;

	std::atomic<bool> m_enabled{false};
	//! Number of feed() calls inside the meter right now. The control thread's
	//! quiesce condition; incremented and decremented by the audio thread only.
	std::atomic<int> m_inFlight{0};
	//! The writer claim: true while one feed() is inside the meter (processBlock + publish).
	//! A second feed exchanges it, sees it held, and drops out before touching the meter.
	std::atomic<bool> m_writing{false};

	//! Seqlock sequence over the published fields: even = no batch in flight,
	//! odd = a feed publish or a clearMeasurement() is between its first and last
	//! store. Written only by adding 2 per batch (one increment to odd, one back
	//! to even); read by snapshot(). The two batch writers never overlap (see the
	//! class threading contract), so parity is never corrupted by racing writers.
	std::atomic<std::uint64_t> m_publishSequence{0};
	std::atomic<std::uint64_t> m_blocksFed{0};
	std::atomic<std::uint64_t> m_framesFed{0};
	std::atomic<float> m_integratedLufs{LufsMeter::MinusInfinity};
	std::atomic<float> m_momentaryLufs{LufsMeter::MinusInfinity};
	std::atomic<float> m_shortTermLufs{LufsMeter::MinusInfinity};
	std::atomic<float> m_shortTermMaxLufs{LufsMeter::MinusInfinity};
	std::atomic<float> m_truePeakDbtp{LufsMeter::MinusInfinity};
	std::atomic<float> m_loudnessRangeLu{LufsMeter::MinusInfinity};
	std::atomic<float> m_peakToLoudnessRatioDb{LufsMeter::MinusInfinity};
	//! Q050-100: independent of m_enabled, because a peak watch has to work before the
	//! loudness tap is armed. Audio thread writes it; any thread reads it.
	std::atomic<float> m_samplePeak{0.f};

	//! The loudest short-term window so far. Written by the audio thread only
	//! (the same rule LoudnessReport::m_shortTermMax follows on the render
	//! path), published through m_shortTermMaxLufs.
	float m_shortTermMax = LufsMeter::MinusInfinity;
	//! Sub-blocks the meter had closed when the windowed readings were last
	//! published. Audio thread writes it; the control thread zeroes it only with
	//! the tap quiet (clearMeasurement()).
	std::uint64_t m_publishedSubBlocks = 0;
};

#ifdef LMMS_TESTING
//! TEST SEAM: overrides the next control-side quiet wait without sleeping.
LMMS_EXPORT void setMasterLoudnessTapNextQuietWaitResultForTesting(bool quiet) noexcept;

//! TEST SEAM: called inside feed() after the meter has been entered and before the block is
//! measured, so a test can hold one feed in flight (a latch) while a second feed arrives,
//! exactly as a second writer would interleave. Production never installs a hook.
using MasterLoudnessFeedHook = void (*)();
LMMS_EXPORT void setMasterLoudnessTapFeedHookForTesting(MasterLoudnessFeedHook hook) noexcept;

//! TEST SEAM: called inside snapshot() after the counters have been read and before the
//! loudness values, so a test can run a whole reset/feed between the two halves of one
//! snapshot read - the exact interleaving a concurrent reset produces - without racing.
//! Production never installs a hook.
using MasterLoudnessSnapshotHook = void (*)();
LMMS_EXPORT void setMasterLoudnessTapSnapshotHookForTesting(MasterLoudnessSnapshotHook hook) noexcept;
#endif

} // namespace lmms

#endif // LMMS_MASTER_LOUDNESS_TAP_H
