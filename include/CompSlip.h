/*
 * CompSlip.h - a comped audio take sounds its slipped segments slipped (0.5.0 E2)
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
#ifndef LMMS_COMP_SLIP_H
#define LMMS_COMP_SLIP_H

#include <array>
#include <memory>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "LmmsTypes.h"
#include "Sample.h"
#include "TakeLane.h"
#include "lmms_export.h"

namespace lmms
{

class SampleClip;
class SampleFrame;
class TakeLaneModel;

//! The spans of one take lane a comped play handle gates by, in output frames from the clip's start. A FIXED window
//! of at most Capacity contiguous runs, refilled from the composite as playback passes its last run, so a lane with
//! more runs than that (a legacy project, which the loader keeps unchanged) still plays every span. No allocation, no lock.
class LMMS_EXPORT CompSpanWindow
{
public:
	static constexpr int Capacity = TakeLaneModel::MaxCompositeSpansPerLane;
	using Span = std::pair<f_cnt_t, f_cnt_t>;

	//! Sets the clip and lane the window gates for, and clears it.
	void configure(int lane, int clipStartTick, int clipEndTick, double framesPerTick) noexcept;
	//! One span [0, frames) and no more (an auditioned lane).
	void setWhole(f_cnt_t frames) noexcept;
	//! Refills with the lane's runs that end after @a fromFrame, in order, at most Capacity of them.
	void fill(const std::vector<TakeLaneSegment>& segments, f_cnt_t fromFrame) noexcept;
	//! True when runs remain in the composite beyond the window and playback has passed the window's last run.
	bool needsRefill(f_cnt_t at) const noexcept { return m_hasMore && m_count > 0 && at >= m_spans[static_cast<std::size_t>(m_count - 1)].second; }
	int count() const noexcept { return m_count; }
	const Span& span(int i) const noexcept { return m_spans[static_cast<std::size_t>(i)]; }

private:
	//! The segment's frames from the clip's start; false when it is another lane's or outside the clip.
	bool segmentFrames(const TakeLaneSegment& segment, f_cnt_t& frameFrom, f_cnt_t& frameTo) const noexcept;
	//! Appends the finished @a run unless it ends at or before @a fromFrame; false when the window is full.
	bool appendRun(const Span& run, f_cnt_t fromFrame) noexcept;

	std::array<Span, Capacity> m_spans{};
	int m_count = 0;
	bool m_hasMore = false;
	int m_lane = 0;
	int m_startTick = 0;
	int m_endTick = 0;
	double m_framesPerTick = 0.0;
};

/*! 0.5.0 E2: the slipped reads of one take's play handle.
 *
 *  A composite segment's slip (TakeLaneSegment::sourceOffset, include/TakeLane.h) says: over the segment, read
 *  the lane's take N ticks LATER than its own place. The take's SamplePlayHandle already renders the take at its
 *  own place and gates it by its lane's spans (R3.1); this object renders the same source a second time, N ticks
 *  ahead, and writes that read over the frames of the slipped spans before the gate runs. So a slip change at a
 *  same-lane seam is heard as the new read, while the gate's ramp only guards the edges of a contiguous run of
 *  the lane (a genuine lane switch or the comp's end); a span with no slip is the
 *  handle's own read, untouched.
 *
 *  One READER per distinct slip of the clip's lane (at most MaxReaders; a further slip plays unslipped), each a
 *  Sample::PlaybackState that starts the slip's frames after the handle's own and is played every period with the
 *  handle's own ratio - LOCKSTEP, so it stays exactly the slip ahead wherever the handle is. A read past the
 *  take's window is silence: the take does not reach there. Every slipped span of the clip's lane is kept: the
 *  spans live in a FIXED window of at most MaxSpans spans, refilled from the composite as playback passes its
 *  last span (the CompSpanWindow pattern above), so a lane with more slipped spans than the window - an
 *  in-budget comp at the authoring limit, or a legacy loaded composite over it - still plays every span slipped.
 *
 *  Scope, stated: built only for a take that renders linearly at its own pitch (no warp markers, no source tempo,
 *  not through the pitch-keeping stretcher) - the lockstep needs one ratio for both reads, which a warp's
 *  position-dependent rate does not give. Such a take, and an auditioned lane, play unslipped. A slipped span
 *  sounds where the take's clip is on the timeline (its handle's lifetime); the slip chooses what it reads there.
 *
 *  Threading: create() runs where the handle is constructed, on the audio thread's scheduling path. It first
 *  settles the composite without allocating: a composite with no qualifying slipped span returns nullptr having
 *  allocated nothing, so scheduling such a clip stays allocation-free. Only a composite that does have slipped
 *  spans allocates the readers object (as it always did). render() is the audio thread's and neither allocates
 *  nor locks; its refill reads the composite the way the comp gate's refill does, under the engine change guard
 *  every composite mutation takes, so the segment list never changes mid-period.
 */
class LMMS_EXPORT CompSlipReaders
{
public:
	static constexpr int MaxReaders = 4;
	//! The fixed span window's capacity: the authoring budget for spans of one lane (a loaded composite over
	//! the budget refills the window and still plays every span).
	static constexpr int MaxSpans = TakeLaneModel::MaxCompositeSpansPerLane;

	/*! The readers for @a clip's slipped spans in @a comp, or nullptr when the clip has none (the handle then pays
	 *  nothing). @a sourceIn is the source frame the handle starts on; @a outputFramesPerTick converts the spans
	 *  to output frames from the clip's start (the frame base SamplePlayHandle's own comp spans use). */
	static std::unique_ptr<CompSlipReaders> create(const TakeLaneModel& comp, const SampleClip& clip, f_cnt_t sourceIn,
		double outputFramesPerTick);

	/*! Audio thread: plays every reader over @a frames with @a ratio (the handle's own) and writes each slipped
	 *  span's frames of @a dst - output frame @a clipFrame from the clip's start onwards - from its reader. */
	void render(const Sample& sample, SampleFrame* dst, f_cnt_t frames, f_cnt_t clipFrame, double ratio);
	//! Prepare/adopt/discard every reader's converter as one state set.
	auto prepareConverterMode(AudioResampler::Mode mode) noexcept -> bool;
	void adoptPreparedConverterMode() noexcept;
	void discardPreparedConverterMode() noexcept;

	int readerCount() const { return m_readerCount; }
	//! Every qualifying slipped span of the clip's lane, settled in create() - not only the window currently held.
	int spanCount() const { return m_totalSpans; }

private:
	struct Span
	{
		f_cnt_t from = 0;
		f_cnt_t to = 0;
		int reader = 0;
	};

	CompSlipReaders() = default;

	//! The segment's frames from the clip's start; false when it is another lane's or outside the clip.
	bool spanFrames(const TakeLaneSegment& segment, f_cnt_t& frameFrom, f_cnt_t& frameTo) const noexcept;
	//! The settled reader of @a slipTicks, or -1 when that slip has none; lookup only, never creates a reader.
	int readerOf(int slipTicks) const noexcept;
	//! Refills the window with the qualifying spans that end after @a fromFrame, in order, at most MaxSpans.
	void fill(f_cnt_t fromFrame) noexcept;
	//! Refills the window when the chunk [@a at, @a at + @a frames) reaches past its last span and more remain.
	void refillIfShort(f_cnt_t at, f_cnt_t frames) noexcept;
	void openReaders(f_cnt_t sourceIn, float sourceFramesPerTick);
	//! Copies the frames of reader @a reader's spans inside [@a at, @a at + @a frames) from @a src to @a dst.
	void copySpans(int reader, const SampleFrame* src, SampleFrame* dst, f_cnt_t frames, f_cnt_t at) const;

	std::array<int, MaxReaders> m_slips{};
	std::array<std::optional<Sample::PlaybackState>, MaxReaders> m_readers;
	int m_readerCount = 0;
	// The fixed window render() copies from; refilled in place, never reallocated.
	std::array<Span, MaxSpans> m_spans{};
	int m_windowCount = 0;
	bool m_hasMore = false;
	//! Settled in create(): every qualifying slipped span, whether or not the window currently holds it.
	int m_totalSpans = 0;
	//! Refill context, settled in create(): the composite (owned by the clip's track, as the gate's model is),
	//! this clip's lane and tick range, and the frame scale its spans were converted with.
	const TakeLaneModel* m_model = nullptr;
	int m_lane = 0;
	int m_startTick = 0;
	int m_endTick = 0;
	double m_framesPerTick = 0.0;
};

} // namespace lmms

#endif // LMMS_COMP_SLIP_H
