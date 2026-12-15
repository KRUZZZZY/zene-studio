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
	std::unique_ptr<CompSlipReaders> readers(new CompSlipReaders());
	// One allocation for every span the composite could give this clip: create() is where the readers
	// themselves are allocated, and render() (the audio thread) only reads the finished vector.
	readers->m_spans.reserve(comp.segments().size());
	const int start = clip.startPosition().getTicks();
	const int end = clip.endPosition().getTicks();
	for (const TakeLaneSegment& segment : comp.segments())
	{
		if (segment.laneIndex != clip.laneIndex() || segment.sourceOffset == 0) { continue; }
		const int from = std::max(segment.beginTick, start);
		const int to = std::min(segment.endTick, end);
		if (to > from) { readers->addSpan(from - start, to - start, segment.sourceOffset, outputFramesPerTick); }
	}
	if (readers->m_spans.empty()) { return nullptr; }
	readers->openReaders(sourceIn, clip.clipFramesPerTick());
	return readers;
}

int CompSlipReaders::readerFor(int slipTicks)
{
	for (int reader = 0; reader < m_readerCount; ++reader)
	{
		if (m_slips[static_cast<std::size_t>(reader)] == slipTicks) { return reader; }
	}
	if (m_readerCount >= MaxReaders) { return -1; }
	m_slips[static_cast<std::size_t>(m_readerCount)] = slipTicks;
	return m_readerCount++;
}

void CompSlipReaders::addSpan(int fromTick, int toTick, int slipTicks, double outputFramesPerTick)
{
	f_cnt_t fromFrame = 0;
	f_cnt_t toFrame = 0;
	// A span whose bounds are not finite frame counts is dropped (before it claims a reader), not stored garbled.
	if (!framesFromTicks(fromTick, outputFramesPerTick, fromFrame) || !framesFromTicks(toTick, outputFramesPerTick, toFrame)) { return; }
	const int reader = readerFor(slipTicks);
	if (reader < 0) { return; }  // a fifth distinct slip plays unslipped (the header's bound)
	m_spans.push_back({fromFrame, toFrame, reader});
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
	for (int reader = 0; reader < m_readerCount; ++reader)
	{
		Sample::PlaybackState& state = *m_readers[static_cast<std::size_t>(reader)];
		// Every period, spans or not: the reader keeps step with the handle's own read.
		for (f_cnt_t done = 0; done < frames;)
		{
			const f_cnt_t count = std::min<f_cnt_t>(frames - done, DEFAULT_BUFFER_SIZE);
			if (!sample.play(chunk.data(), &state, count, Sample::Loop::Off, ratio)) { std::fill_n(chunk.data(), count, SampleFrame{}); }
			copySpans(reader, chunk.data(), dst + done, count, clipFrame + done);
			done += count;
		}
	}
}

void CompSlipReaders::copySpans(int reader, const SampleFrame* src, SampleFrame* dst, f_cnt_t frames, f_cnt_t at) const
{
	for (int i = 0; i < spanCount(); ++i)
	{
		const Span& span = m_spans[static_cast<std::size_t>(i)];
		if (span.reader != reader) { continue; }
		const f_cnt_t from = std::max(span.from, at);
		const f_cnt_t to = std::min(span.to, at + frames);
		if (to > from) { std::copy(src + (from - at), src + (to - at), dst + (from - at)); }
	}
}

} // namespace lmms
