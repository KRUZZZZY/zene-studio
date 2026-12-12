/*
 * ClipAudioLoop.cpp - a sample clip's content looped (and rotated) inside the clip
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

#include "ClipAudioLoop.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "TakeLane.h"
#include "Track.h"

namespace lmms
{

namespace
{

/*! Whether @a frames source frames from @a start lie inside the clip's trimmed window [sourceIn, sourceOut): a loop
 *  outside it would play audio the trim excluded. The window never exceeds the buffer, so this also bounds the loop by
 *  the file. Both operands are 64-bit (frames is at most f_cnt_t's range), so the sum cannot overflow. */
bool insideWindow(const SampleClip& clip, std::int64_t start, std::int64_t frames)
{
	const SampleWindow own = clip.sampleWindow();
	return start >= static_cast<std::int64_t>(own.sourceIn) && start + frames <= static_cast<std::int64_t>(own.sourceOut);
}

bool comped(const SampleClip& clip)
{
	const Track* owner = clip.getTrack();
	return owner != nullptr && (!owner->takeLanes().segments().empty() || owner->takeLanes().auditionLane() >= 0);
}

/*! Source frames for @a ticks at the clip's rate, signed. The magnitude is taken in 64 bits: -INT_MIN has no int, and
 *  std::abs(int) on it is undefined. The product and its guards are TimePos::frames' (which takes no negative tick). */
std::int64_t framesFor(const SampleClip& clip, std::int64_t ticks)
{
	const float framesPerTick = clip.clipFramesPerTick();
	const std::int64_t magnitude = ticks < 0 ? -ticks : ticks;
	const float frameCount = static_cast<float>(magnitude) * framesPerTick;
	if (!std::isfinite(frameCount) || frameCount < 0.0f
		|| static_cast<double>(frameCount) >= static_cast<double>(std::numeric_limits<f_cnt_t>::max())) { return 0; }
	const auto frames = static_cast<std::int64_t>(frameCount);
	return ticks < 0 ? -frames : frames;
}

} // namespace

namespace audioloop
{

QString refusal(const SampleClip& clip)
{
	if (!clip.rendersLinearly()) { return QStringLiteral("a warped or tempo-leading clip's audio cannot loop in this release"); }
	const ClipEdits& edits = clip.clipEdits();
	if (edits.transpose != 0) { return QStringLiteral("a transposed clip's audio cannot loop in this release"); }
	if (edits.hasSpeed()) { return QStringLiteral("a clip that changes speed cannot loop its audio in this release"); }
	if (clip.isRecord()) { return QStringLiteral("a clip armed to record holds no audio to loop"); }
	return QString();
}

bool engaged(const SampleClip& clip)
{
	const ClipEdits& edits = clip.clipEdits();
	if (!edits.hasAudioLoop() || !refusal(clip).isEmpty() || comped(clip)) { return false; }
	return insideWindow(clip, edits.audioLoopStart, edits.audioLoopFrames);
}

std::int64_t elapsedFrames(const SampleClip& clip, TimePos at)
{
	const std::int64_t origin = static_cast<std::int64_t>(clip.startPosition().getTicks())
		+ clip.startTimeOffset().getTicks();
	// ED-021: a frame-exact edit's sub-tick lead holds the audio back, as sourceFrameAt does.
	return framesFor(clip, static_cast<std::int64_t>(at.getTicks()) - origin)
		- static_cast<std::int64_t>(clip.leadFrames());
}

std::int64_t fold(const ClipEdits& edits, std::int64_t position)
{
	const std::int64_t end = edits.audioLoopStart + edits.audioLoopFrames;
	if (edits.audioLoopFrames <= 0 || position < end) { return std::max<std::int64_t>(0, position); }
	return edits.audioLoopStart + (position - edits.audioLoopStart) % edits.audioLoopFrames;
}

SampleWindow window(const SampleClip& clip, TimePos at)
{
	const auto in = static_cast<std::int64_t>(clip.sampleWindow().sourceIn);
	const std::int64_t from = in + std::max<std::int64_t>(0, elapsedFrames(clip, at));
	const std::int64_t to = in + std::max<std::int64_t>(0, elapsedFrames(clip, clip.endPosition()));
	return {static_cast<f_cnt_t>(from), static_cast<f_cnt_t>(std::max(from, to))};
}

bool withLoop(const SampleClip& clip, int startTicks, int lengthTicks, ClipEdits* edits, QString* error)
{
	ClipEdits after = *edits;
	after.audioLoopOffset = 0;  // a new loop (or none) plays from the in-point again
	if (lengthTicks <= 0)
	{
		after.audioLoopStart = 0;
		after.audioLoopFrames = 0;
		*edits = after;
		return true;
	}
	const SampleWindow own = clip.sampleWindow();
	const std::int64_t start = static_cast<std::int64_t>(own.sourceIn) + framesFor(clip, startTicks);
	const std::int64_t frames = framesFor(clip, lengthTicks);
	if (start < static_cast<std::int64_t>(own.sourceIn))
	{
		*error = QStringLiteral("a loop starting %1 ticks from the clip's start falls before its audio").arg(startTicks);
		return false;
	}
	if (frames <= 0 || !insideWindow(clip, start, frames))
	{
		*error = QStringLiteral("a loop of %1 ticks from %2 ticks after the clip's start runs past the end of its audio "
			"(%3 source frames)").arg(lengthTicks).arg(startTicks).arg(own.sourceOut);
		return false;
	}
	after.audioLoopStart = start;
	after.audioLoopFrames = frames;
	*edits = after;
	return true;
}

namespace
{

//! The loop a rotation turns inside: the clip's own, or (none yet) one over exactly the audio the clip plays.
bool rotationLoop(const SampleClip& clip, std::int64_t first, ClipEdits* edits, QString* error)
{
	if (first < 0)
	{
		*error = QStringLiteral("the clip's audio starts after the clip, so its content cannot turn round");
		return false;
	}
	if (edits->hasAudioLoop()) { return true; }
	const SampleWindow own = clip.sampleWindow();
	const auto in = static_cast<std::int64_t>(own.sourceIn);
	const std::int64_t last = elapsedFrames(clip, clip.endPosition());
	if (last <= first || in + last > static_cast<std::int64_t>(own.sourceOut))
	{
		*error = QStringLiteral("the clip is longer than its audio: loop it first (clip.set_loop), then rotate the loop");
		return false;
	}
	edits->audioLoopStart = in + first;
	edits->audioLoopFrames = last - first;
	edits->audioLoopOffset = 0;
	return true;
}

std::int64_t wrapped(std::int64_t value, std::int64_t span) { return (value % span + span) % span; }

} // namespace

bool rotated(const SampleClip& clip, int amountTicks, ClipEdits* edits, bool* turned, QString* error)
{
	ClipEdits after = clip.clipEdits();
	const auto in = static_cast<std::int64_t>(clip.sampleWindow().sourceIn);
	const std::int64_t first = elapsedFrames(clip, clip.startPosition());
	if (!rotationLoop(clip, first, &after, error)) { return false; }
	// The source frame the clip's first tick plays now; a rotation by A plays, at every tick, what A earlier did.
	const std::int64_t now = fold(after, in + after.audioLoopOffset + first);
	if (now < after.audioLoopStart)
	{
		*error = QStringLiteral("the clip starts before its loop, and that part does not repeat: only content that loops "
			"from the clip's start can turn round (set the loop's start to 0)");
		return false;
	}
	const std::int64_t shift = wrapped(framesFor(clip, amountTicks), after.audioLoopFrames);
	*turned = shift != 0;
	if (!*turned) { return true; }
	const std::int64_t next = after.audioLoopStart + wrapped(now - after.audioLoopStart - shift, after.audioLoopFrames);
	after.audioLoopOffset = next - in - first;
	*edits = after;
	return true;
}

} // namespace audioloop

/*! 0.5.0 ED-029 (audio): a looped clip plays a copy of its Sample (the same shared buffer: no allocation) whose loop
 *  points are the clip's loop, in Sample::Loop::On, starting from the folded frame this pass begins on. The window
 *  SampleTrack handed over is unfolded (audioloop::window), so the handle's length and its envelope start were
 *  already derived from it; only the frame the render reads first is folded here. */
void SamplePlayHandle::snapshotAudioLoop(const SampleClip* clip, const SampleWindow& window)
{
	if (!audioloop::engaged(*clip)) { return; }
	const ClipEdits& edits = clip->clipEdits();
	const auto in = static_cast<std::int64_t>(clip->sampleWindow().sourceIn);
	const std::int64_t elapsed = static_cast<std::int64_t>(window.sourceIn) - in;
	const std::int64_t first = audioloop::fold(edits, in + edits.audioLoopOffset + elapsed);
	m_loopSample.emplace(*m_sample);
	m_loopSample->setAllPointFrames(0, static_cast<int>(m_loopSample->sampleSize()), static_cast<int>(edits.audioLoopStart),
		static_cast<int>(edits.audioLoopStart + edits.audioLoopFrames));
	m_sample = &*m_loopSample;
	m_state.setFrameIndex(static_cast<int>(first));
	m_loopMode = Sample::Loop::On;
}

} // namespace lmms
