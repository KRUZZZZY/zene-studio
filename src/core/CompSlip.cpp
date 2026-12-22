/*
 * CompSlip.cpp - a comped audio take sounds its slipped segments slipped (0.5.0 E2)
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

#include "CompSlip.h"

#include <algorithm>
#include <cmath>

#include "AudioEngine.h"  // DEFAULT_BUFFER_SIZE
#include "SampleClip.h"
#include "SampleFrame.h"
#include "TakeLane.h"
#include "TimePos.h"

namespace lmms
{

namespace
{

//! @a ticks at @a framesPerTick as frames, rounded; false (frames untouched) when the product is not a finite,
//! non-negative number below 2^62 - llround of NaN, infinity or an out-of-range value is unspecified.
bool framesFromTicks(int ticks, double framesPerTick, f_cnt_t& frames) noexcept
{
	const double product = static_cast<double>(ticks) * framesPerTick;
	if (!std::isfinite(product) || product < 0.0 || product >= 0x1p62) { return false; }
	frames = static_cast<f_cnt_t>(std::llround(product));
	return true;
}

//! The settled slips of one create(): the first MaxReaders distinct slips (in composite order) and the count
//! of every qualifying span - a span on the clip's lane, slipped, inside the clip, whose bounds convert to
//! finite frames and whose slip has a reader. Settled on the stack before anything is allocated, so a
//! composite with no qualifying span allocates nothing at all.
struct SettledSlips
{
	std::array<int, CompSlipReaders::MaxReaders> slips{};
	int count = 0;
	int total = 0;
};

//! The index of @a slipTicks in the settled slips, claiming the next slot for a new one; -1 when all are taken.
int claimSettledSlip(SettledSlips& settled, int slipTicks) noexcept
{
	for (int reader = 0; reader < settled.count; ++reader)
	{
		if (settled.slips[static_cast<std::size_t>(reader)] == slipTicks) { return reader; }
	}
	if (settled.count >= CompSlipReaders::MaxReaders) { return -1; }
	settled.slips[static_cast<std::size_t>(settled.count)] = slipTicks;
	return settled.count++;
}

SettledSlips settleSlips(const std::vector<TakeLaneSegment>& segments, int lane, int startTick, int endTick,
	double framesPerTick) noexcept
{
	SettledSlips settled;
	for (const TakeLaneSegment& segment : segments)
	{
		if (segment.laneIndex != lane || segment.sourceOffset == 0) { continue; }
		const int from = std::max(segment.beginTick, startTick);
		const int to = std::min(segment.endTick, endTick);
		if (to <= from) { continue; }
		f_cnt_t frameFrom = 0;
		f_cnt_t frameTo = 0;
		// Bounds that do not convert are dropped before the span claims a reader (the non-finite guard).
		if (!framesFromTicks(from - startTick, framesPerTick, frameFrom)
			|| !framesFromTicks(to - startTick, framesPerTick, frameTo)) { continue; }
		if (claimSettledSlip(settled, segment.sourceOffset) < 0) { continue; }
		++settled.total;
	}
	return settled;
}

} // namespace

void CompSpanWindow::configure(int lane, int clipStartTick, int clipEndTick, double framesPerTick) noexcept
{
	m_lane = lane;
	m_startTick = clipStartTick;
	m_endTick = clipEndTick;
	m_framesPerTick = framesPerTick;
	m_count = 0;
	m_hasMore = false;
}

void CompSpanWindow::setWhole(f_cnt_t frames) noexcept
{
	m_spans[0] = {0, frames};
	m_count = 1;
	m_hasMore = false;
}

bool CompSpanWindow::segmentFrames(const TakeLaneSegment& segment, f_cnt_t& frameFrom, f_cnt_t& frameTo) const noexcept
{
	if (segment.laneIndex != m_lane) { return false; }
	const int from = std::max(segment.beginTick, m_startTick);
	const int to = std::min(segment.endTick, m_endTick);
	if (to <= from) { return false; }
	return framesFromTicks(from - m_startTick, m_framesPerTick, frameFrom) && framesFromTicks(to - m_startTick, m_framesPerTick, frameTo);
}

bool CompSpanWindow::appendRun(const Span& run, f_cnt_t fromFrame) noexcept
{
	if (run.second <= fromFrame) { return true; }  // already played past
	if (m_count >= Capacity)
	{
		m_hasMore = true;
		return false;
	}
	m_spans[static_cast<std::size_t>(m_count++)] = run;
	return true;
}

void CompSpanWindow::fill(const std::vector<TakeLaneSegment>& segments, f_cnt_t fromFrame) noexcept
{
	m_count = 0;
	m_hasMore = false;
	// Fold contiguous spans of THIS lane for the gate. The model keeps a same-lane pair apart when their slips
	// differ (a seam in what the take reads), but the take itself is one continuous run there: ramping at their
	// shared tick would fade the take out and back in although its lane never changed. Genuine lane switches stay
	// holes between runs and keep their ramps at the run's edges. A run is appended only once complete, so the
	// capacity never cuts a stored run short.
	Span pending{};
	bool hasPending = false;
	for (const TakeLaneSegment& segment : segments)
	{
		f_cnt_t frameFrom = 0;
		f_cnt_t frameTo = 0;
		if (!segmentFrames(segment, frameFrom, frameTo)) { continue; }
		if (hasPending && pending.second == frameFrom)
		{
			pending.second = frameTo;
			continue;
		}
		if (hasPending && !appendRun(pending, fromFrame)) { return; }
		pending = {frameFrom, frameTo};
		hasPending = true;
	}
	if (hasPending) { appendRun(pending, fromFrame); }
}

std::unique_ptr<CompSlipReaders> CompSlipReaders::create(const TakeLaneModel& comp, const SampleClip& clip,
	f_cnt_t sourceIn, double outputFramesPerTick)
{
	// An auditioned lane sounds whole and unslipped; the comp is set aside (R3.1).
	if (comp.auditionLane() >= 0 || !(outputFramesPerTick > 0.0) || !std::isfinite(outputFramesPerTick)) { return nullptr; }
	const int start = clip.startPosition().getTicks();
	const int end = clip.endPosition().getTicks();
	// Settle first, allocating nothing: only a composite with a qualifying slipped span goes on to
	// allocate the readers object below, so scheduling a comped clip without one stays allocation-free.
	const SettledSlips settled = settleSlips(comp.segments(), clip.laneIndex(), start, end, outputFramesPerTick);
	if (settled.total == 0) { return nullptr; }
	std::unique_ptr<CompSlipReaders> readers(new CompSlipReaders());
	readers->m_slips = settled.slips;
	readers->m_readerCount = settled.count;
	readers->m_totalSpans = settled.total;
	readers->m_model = &comp;
	readers->m_lane = clip.laneIndex();
	readers->m_startTick = start;
	readers->m_endTick = end;
	readers->m_framesPerTick = outputFramesPerTick;
	readers->openReaders(sourceIn, clip.clipFramesPerTick());
	readers->fill(0);
	return readers;
}

bool CompSlipReaders::spanFrames(const TakeLaneSegment& segment, f_cnt_t& frameFrom, f_cnt_t& frameTo) const noexcept
{
	if (segment.laneIndex != m_lane) { return false; }
	const int from = std::max(segment.beginTick, m_startTick);
	const int to = std::min(segment.endTick, m_endTick);
	if (to <= from) { return false; }
	return framesFromTicks(from - m_startTick, m_framesPerTick, frameFrom)
		&& framesFromTicks(to - m_startTick, m_framesPerTick, frameTo);
}

int CompSlipReaders::readerOf(int slipTicks) const noexcept
{
	for (int reader = 0; reader < m_readerCount; ++reader)
	{
		if (m_slips[static_cast<std::size_t>(reader)] == slipTicks) { return reader; }
	}
	return -1;
}

void CompSlipReaders::fill(f_cnt_t fromFrame) noexcept
{
	m_windowCount = 0;
	m_hasMore = false;
	if (m_model == nullptr) { return; }
	for (const TakeLaneSegment& segment : m_model->segments())
	{
		f_cnt_t frameFrom = 0;
		f_cnt_t frameTo = 0;
		if (!spanFrames(segment, frameFrom, frameTo) || segment.sourceOffset == 0) { continue; }
		const int reader = readerOf(segment.sourceOffset);
		if (reader < 0 || frameTo <= fromFrame) { continue; }
		if (m_windowCount >= MaxSpans)
		{
			m_hasMore = true;
			return;
		}
		m_spans[static_cast<std::size_t>(m_windowCount++)] = {frameFrom, frameTo, reader};
	}
}

void CompSlipReaders::refillIfShort(f_cnt_t at, f_cnt_t frames) noexcept
{
	if (m_model == nullptr || !m_hasMore) { return; }
	if (m_windowCount == 0 || at + frames > m_spans[static_cast<std::size_t>(m_windowCount - 1)].to) { fill(at); }
}

void CompSlipReaders::openReaders(f_cnt_t sourceIn, float sourceFramesPerTick)
{
	for (int reader = 0; reader < m_readerCount; ++reader)
	{
		auto& state = m_readers[static_cast<std::size_t>(reader)];
		state.emplace(AudioResampler::RealtimeVoiceTag{});
		state->setFrameIndex(static_cast<int>(sourceIn + TimePos(m_slips[static_cast<std::size_t>(reader)]).frames(sourceFramesPerTick)));
	}
}

auto CompSlipReaders::prepareConverterMode(AudioResampler::Mode mode) noexcept -> bool
{
	for (int reader = 0; reader < m_readerCount; ++reader)
	{
		auto& state = m_readers[static_cast<std::size_t>(reader)];
		if (!state || state->prepareConverterMode(mode)) { continue; }
		for (int done = 0; done < reader; ++done)
		{
			auto& prepared = m_readers[static_cast<std::size_t>(done)];
			if (prepared) { prepared->discardPreparedConverterMode(); }
		}
		return false;
	}
	return true;
}

void CompSlipReaders::adoptPreparedConverterMode() noexcept
{
	for (int reader = 0; reader < m_readerCount; ++reader)
	{
		auto& state = m_readers[static_cast<std::size_t>(reader)];
		if (state) { state->adoptPreparedConverterMode(); }
	}
}

void CompSlipReaders::discardPreparedConverterMode() noexcept
{
	for (int reader = 0; reader < m_readerCount; ++reader)
	{
		auto& state = m_readers[static_cast<std::size_t>(reader)];
		if (state) { state->discardPreparedConverterMode(); }
	}
}

void CompSlipReaders::render(const Sample& sample, SampleFrame* dst, f_cnt_t frames, f_cnt_t clipFrame, double ratio)
{
	std::array<SampleFrame, DEFAULT_BUFFER_SIZE> chunk;
	// Chunk-outer, reader-inner: the window refills once per chunk (keeping the spans that overlap it),
	// then every reader plays this chunk - each reader still sees its own chunks in the same order and
	// keeps step with the handle's own read, spans or not.
	for (f_cnt_t done = 0; done < frames;)
	{
		const f_cnt_t count = std::min<f_cnt_t>(frames - done, DEFAULT_BUFFER_SIZE);
		refillIfShort(clipFrame + done, count);
		for (int reader = 0; reader < m_readerCount; ++reader)
		{
			Sample::PlaybackState& state = *m_readers[static_cast<std::size_t>(reader)];
			if (!sample.play(chunk.data(), &state, count, Sample::Loop::Off, ratio)) { std::fill_n(chunk.data(), count, SampleFrame{}); }
			copySpans(reader, chunk.data(), dst + done, count, clipFrame + done);
		}
		done += count;
	}
}

void CompSlipReaders::copySpans(int reader, const SampleFrame* src, SampleFrame* dst, f_cnt_t frames, f_cnt_t at) const
{
	for (int i = 0; i < m_windowCount; ++i)
	{
		const Span& span = m_spans[static_cast<std::size_t>(i)];
		if (span.reader != reader) { continue; }
		const f_cnt_t from = std::max(span.from, at);
		const f_cnt_t to = std::min(span.to, at + frames);
		if (to > from) { std::copy(src + (from - at), src + (to - at), dst + (from - at)); }
	}
}

} // namespace lmms
