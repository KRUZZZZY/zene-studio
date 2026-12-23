/*
 * ClipPreFades.cpp - an audio clip that sounds before its start and after its end (0.5.0 ED-179)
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
#include "ClipPreFades.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "AudioEngine.h"
#include "ClipAudioLoop.h"
#include "ClipEdits.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "TakeLane.h"
#include "Track.h"

namespace lmms
{

namespace
{

//! The clip's Sample, read only (SampleClip has no const accessor).
const Sample& sampleOf(const SampleClip& clip) { return const_cast<SampleClip&>(clip).sample(); }

bool comped(const SampleClip& clip)
{
	const Track* owner = clip.getTrack();
	return owner != nullptr && (!owner->takeLanes().segments().empty() || owner->takeLanes().auditionLane() >= 0);
}

std::int64_t framesAt(double ticks, double framesPerTick) { return static_cast<std::int64_t>(std::llround(ticks * framesPerTick)); }

//! Ticks spanned by @a frames at @a framesPerTick, saturated to the int tick range the
//! pre-fade settings are stored in. The wide count is clamped BEFORE the narrowing cast:
//! a hidden lead/tail past INT_MAX ticks (a low source rate at a high tempo, whatever the
//! frame count) otherwise converts out of range - undefined behaviour that in practice
//! reads as INT_MIN and erases the pre-fade. Saturating keeps the authored (int) pre-fade.
int ticksForFrames(double frames, double framesPerTick)
{
	const double ticks = std::floor(frames / framesPerTick);
	if (!(ticks > 0.0)) { return 0; }
	if (ticks >= static_cast<double>(std::numeric_limits<int>::max())) { return std::numeric_limits<int>::max(); }
	return static_cast<int>(ticks);
}

//! A source frame for Sample's int start/end setters, saturated to their range instead of
//! wrapping a wide window index to a negative frame.
int sampleFrame(f_cnt_t frame)
{
	return static_cast<int>(std::min(frame, static_cast<f_cnt_t>(std::numeric_limits<int>::max())));
}

//! The tick the clip's source frame 0 sits at, widened: start + offset of a malformed project can pass the tick range.
std::int64_t originOf(const SampleClip& clip)
{
	return static_cast<std::int64_t>(clip.startPosition().getTicks()) + static_cast<std::int64_t>(clip.startTimeOffset().getTicks());
}

//! @a ticks held in the tick range, so a span edge never wraps.
TimePos clampedTick(std::int64_t ticks)
{
	return TimePos(static_cast<tick_t>(std::clamp<std::int64_t>(ticks, std::numeric_limits<tick_t>::min(), std::numeric_limits<tick_t>::max())));
}

//! The source frame under the clip's end, where its hidden tail begins.
std::int64_t endFrame(const SampleClip& clip, double framesPerTick)
{
	const std::int64_t span = static_cast<std::int64_t>(clip.endPosition().getTicks()) - originOf(clip);
	return static_cast<std::int64_t>(clip.sampleWindow().sourceIn) + framesAt(static_cast<double>(span), framesPerTick);
}

//! leadTicks' mirror: the pre-fade-out, no longer than the source frames after the clip's end, so the ramp
//! reaches silence before the audio runs out (a clip longer than its audio has no hidden tail).
int tailTicks(const SampleClip& clip)
{
	const double framesPerTick = clip.clipFramesPerTick();
	if (framesPerTick <= 0.0) { return 0; }
	const std::int64_t atEnd = endFrame(clip, framesPerTick);
	if (atEnd > static_cast<std::int64_t>(clip.sampleWindow().sourceOut)) { return 0; }
	const auto hidden = static_cast<double>(sampleOf(clip).sampleSize()) - static_cast<double>(atEnd);
	return std::clamp(clip.clipEdits().preFadeOutTicks, 0, ticksForFrames(hidden, framesPerTick));
}

} // namespace

namespace prefades
{

bool engaged(const SampleClip& clip)
{
	const ClipEdits& edits = clip.clipEdits();
	return edits.hasPreFade() && clip.rendersLinearly() && edits.transpose == 0 && !edits.hasSpeed() && !clip.isRecord()
		&& !sampleOf(clip).reversed() && !comped(clip) && !audioloop::engaged(clip);  // ED-029: a looped clip plays its loop
}

int leadTicks(const SampleClip& clip)
{
	const double framesPerTick = clip.clipFramesPerTick();
	if (framesPerTick <= 0.0) { return 0; }
	const int available = ticksForFrames(static_cast<double>(clip.sampleWindow().sourceIn), framesPerTick);
	return std::clamp(clip.clipEdits().preFadeInTicks, 0, available);
}

TimePos spanStart(const SampleClip& clip)
{
	return engaged(clip) ? clampedTick(static_cast<std::int64_t>(clip.startPosition().getTicks()) - leadTicks(clip)) : clip.startPosition();
}

TimePos spanEnd(const SampleClip& clip)
{
	return engaged(clip) ? clampedTick(static_cast<std::int64_t>(clip.endPosition().getTicks()) + tailTicks(clip)) : clip.endPosition();
}

SampleWindow window(const SampleClip& clip, TimePos at)
{
	if (!engaged(clip)) { return {clip.sourceFrameAt(at), clip.sourceFrameAt(clip.endPosition())}; }
	const double framesPerTick = clip.clipFramesPerTick();
	const SampleWindow own = clip.sampleWindow();
	const std::int64_t origin = originOf(clip);
	const auto size = static_cast<std::int64_t>(sampleOf(clip).sampleSize());
	const auto in = static_cast<std::int64_t>(own.sourceIn);
	const auto out = static_cast<std::int64_t>(own.sourceOut);
	const std::int64_t from = in + framesAt(static_cast<double>(static_cast<std::int64_t>(at.getTicks()) - origin), framesPerTick);
	// The hidden tail is the audio under the clip's end and after it; a clip longer than its audio has none.
	const std::int64_t atEnd = endFrame(clip, framesPerTick);
	const std::int64_t to = atEnd <= out ? atEnd + framesAt(tailTicks(clip), framesPerTick) : out;
	return {static_cast<f_cnt_t>(std::clamp<std::int64_t>(from, 0, size)), static_cast<f_cnt_t>(std::clamp<std::int64_t>(to, 0, size))};
}

} // namespace prefades

void SamplePlayHandle::snapshotPreFades(const SampleClip* clip, const SampleWindow& window)
{
	if (!prefades::engaged(*clip) || m_clipFrames == 0) { return; }
	// The ramps as scheduled - the pre-fades clamped to the hidden audio there is - so each starts (or ends) silent.
	m_preFadeSpan = {static_cast<std::int64_t>(m_clipFrames), framesAt(prefades::leadTicks(*clip), m_outputFramesPerTick),
		framesAt(tailTicks(*clip), m_outputFramesPerTick), static_cast<std::int64_t>(m_fadeInFrames),
		static_cast<std::int64_t>(m_fadeOutFrames), static_cast<std::int64_t>(m_fadeInOffsetFrames),
		static_cast<std::int64_t>(m_fadeOutOffsetFrames), m_edits.fadeOffsetGap};
	const SampleWindow own = clip->sampleWindow();
	const double ratio = static_cast<double>(Engine::audioEngine()->outputSampleRate()) / static_cast<double>(m_sample->sampleRate());
	m_preRollFrames = window.sourceIn < own.sourceIn ? framesAt(static_cast<double>(own.sourceIn - window.sourceIn), ratio) : 0;
	// A copy of the clip's Sample (the same shared buffer: no allocation) whose window reaches past the clip's own.
	m_preFadeSample.emplace(*m_sample);
	m_preFadeSample->setStartFrame(sampleFrame(window.sourceIn));
	m_preFadeSample->setEndFrame(sampleFrame(window.sourceOut));
	m_sample = &*m_preFadeSample;
	m_preFaded = true;
}

void SamplePlayHandle::applyPreFaded(SampleFrame* buffer, f_cnt_t frames) const
{
	const std::int64_t base = static_cast<std::int64_t>(m_envelopeStart + m_frame) - m_preRollFrames;
	const double perTick = std::max(1e-9, m_outputFramesPerTick);
	const float from = envelopeGainAt(m_edits, static_cast<double>(base) / perTick);
	const float to = envelopeGainAt(m_edits, static_cast<double>(base + static_cast<std::int64_t>(frames)) / perTick);
	const float step = frames > 0 ? (to - from) / static_cast<float>(frames) : 0.f;
	// Q050-125: the clip's polarity multiplies in here, the same signed gain stage as the plain path.
	const float sign = m_edits.polaritySign();
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		const std::int64_t at = base + static_cast<std::int64_t>(f);
		float fade = preFadedGainAt(m_preFadeSpan, at, m_edits.fadeInShape, m_edits.fadeOutShape);
		// The automatic edge fade, kept apart from the ramps when the clip has an offset fade (snapshotClipEdits).
		if (m_edgeFadeFrames > 0 && at >= 0 && at < static_cast<std::int64_t>(m_clipFrames))
		{
			fade *= clipFadeGainAt(static_cast<f_cnt_t>(at), m_clipFrames, m_edgeFadeFrames, m_edgeFadeFrames,
				m_edits.fadeInShape, m_edits.fadeOutShape);
		}
		const float gain = sign * m_edits.gain * fade * (from + step * static_cast<float>(f));
		buffer[f][0] *= gain;
		buffer[f][1] *= gain;
	}
}

} // namespace lmms
