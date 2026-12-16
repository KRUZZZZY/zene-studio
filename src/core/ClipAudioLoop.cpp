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

//! Where the exact sum of a pass's three frame terms sits relative to the 64-bit range.
enum class SumSide { Inside, Above, Below };

/*! The exact sum of three frame terms, which a project file's stored rotation offset can push out of the 64-bit
 *  range. `value` is the exact sum when `side` is `Inside`; otherwise only the side, which is all the fold needs:
 *  how far the true value lies past the limit decides WHERE a pass starts, so a sum held at the limit would start
 *  two passes a frame apart on the same loop frame (cluster new-p14-440-port, round 3). */
struct FrameSum
{
	std::int64_t value = 0;
	SumSide side = SumSide::Inside;
};

//! @a value as the zero or one the 64-bit carries of `sumFrames` are counted with.
std::int64_t isNegative(std::int64_t value) { return value < 0 ? 1 : 0; }

/*! @a a + @a b + @a c exactly, reporting the side of the range it leaves instead of overflowing. Unsigned 64-bit
 *  arithmetic is well defined (it wraps modulo 2^64) where signed overflow is not: `low` is the sum modulo 2^64 and
 *  `carry` counts the multiples of 2^64 the unsigned additions wrapped, so the true value is `low` plus
 *  (`carry` - the number of negative terms) multiples of 2^64. */
FrameSum sumFrames(std::int64_t a, std::int64_t b, std::int64_t c)
{
	const auto ua = static_cast<std::uint64_t>(a);
	const auto ub = static_cast<std::uint64_t>(b);
	const auto uc = static_cast<std::uint64_t>(c);
	const std::uint64_t partial = ua + ub;
	const std::uint64_t low = partial + uc;
	const auto carry = static_cast<std::int64_t>((partial < ua ? 1u : 0u) + (low < partial ? 1u : 0u));
	const auto negatives = isNegative(a) + isNegative(b) + isNegative(c);
	const auto multiples = carry - negatives;  // -3..2
	if (multiples > 0) { return {0, SumSide::Above}; }        // at least 2^64
	if (multiples < -1) { return {0, SumSide::Below}; }       // at most -2^64
	if (multiples == 0)
	{
		if (low > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) { return {0, SumSide::Above}; }
		return {static_cast<std::int64_t>(low), SumSide::Inside};
	}
	// One multiple of 2^64 below `low`: the value is low - 2^64, inside the range exactly when low >= 2^63, and then
	// the conversion is that value (C++20 defines it modulo 2^64).
	if (low < (std::uint64_t{1} << 63)) { return {0, SumSide::Below}; }
	return {static_cast<std::int64_t>(low), SumSide::Inside};
}

//! The non-negative remainder of @a value modulo @a span (@a span > 0), exact for every 64-bit value: `%` is signed,
//! so the remainder is below the span in magnitude and adding the span to a negative one cannot overflow.
std::uint64_t residueOf(std::int64_t value, std::int64_t span)
{
	const std::int64_t remainder = value % span;
	return static_cast<std::uint64_t>(remainder < 0 ? remainder + span : remainder);
}

/*! The frame a pass beginning @a in + @a offset + @a elapsed frames plays, folded into the loop exactly.
 *
 *  `fold` takes ONE position; these three terms are summed here so that a stored offset that leaves the 64-bit range
 *  keeps the pass's phase instead of being held at a limit. Inside the range this is `fold` itself. Above it the true
 *  position is past the loop's end - the end is representable, checked first - so the frame is the loop's start plus
 *  the remainder of the true position modulo the loop, each term reduced before they are added, which is exact for
 *  every 64-bit value. Below the range it is 0, which is what `fold` gives a position before the loop. A range that is
 *  not a loop, or whose end the frame count cannot hold, keeps `fold`'s clamp. */
std::int64_t foldedFrom(const ClipEdits& edits, std::int64_t in, std::int64_t offset, std::int64_t elapsed)
{
	const FrameSum sum = sumFrames(in, offset, elapsed);
	const std::int64_t start = edits.audioLoopStart;
	const std::int64_t frames = edits.audioLoopFrames;
	if (frames <= 0 || start > std::numeric_limits<std::int64_t>::max() - frames)
	{
		return sum.side == SumSide::Inside ? std::max<std::int64_t>(0, sum.value)
			: (sum.side == SumSide::Above ? std::numeric_limits<std::int64_t>::max() : 0);
	}
	if (sum.side == SumSide::Inside) { return audioloop::fold(edits, sum.value); }
	if (sum.side == SumSide::Below) { return 0; }
	// Above: `in - start` is representable (both are frame positions, in >= 0), and each term is reduced before the
	// three are added - pairwise, so no unsigned sum can wrap - which keeps the phase exact.
	const auto span = static_cast<std::uint64_t>(frames);
	const std::uint64_t phase = (((residueOf(in - start, frames) + residueOf(offset, frames)) % span)
		+ residueOf(elapsed, frames)) % span;
	return start + static_cast<std::int64_t>(phase);
}

/*! Whether @a frames source frames from @a start lie inside the clip's trimmed window [sourceIn, sourceOut): a loop
 *  outside it would play audio the trim excluded. The window never exceeds the buffer, so this also bounds the loop by
 *  the file. The END is compared as a DISTANCE, never as a sum: `loopfrom` and `loopframes` are read from a project
 *  file as 64-bit values, so `start + frames` can overflow a signed 64-bit integer - undefined behaviour, and on this
 *  compiler a wrapped negative value that passed `<= sourceOut` (cluster new-p14-440-port). */
bool insideWindow(const SampleClip& clip, std::int64_t start, std::int64_t frames)
{
	const SampleWindow own = clip.sampleWindow();
	const auto in = static_cast<std::int64_t>(own.sourceIn);
	const auto out = static_cast<std::int64_t>(own.sourceOut);
	return start >= in && start <= out && frames <= out - start;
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
	const std::int64_t start = edits.audioLoopStart;
	const std::int64_t frames = edits.audioLoopFrames;
	// A range whose end does not fit the frame count it is stored in is not a loop - a project file can name one
	// (cluster new-p14-440-port). There is no end to fold at, and start + frames would overflow.
	if (frames <= 0 || start > std::numeric_limits<std::int64_t>::max() - frames) { return std::max<std::int64_t>(0, position); }
	const std::int64_t end = start + frames;
	if (position < end) { return std::max<std::int64_t>(0, position); }
	// Here position >= end > start, so the difference is representable however large the stored position is.
	return start + (position - start) % frames;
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
	// The offset is the project file's, so the sum is taken exactly rather than held at a limit: the gesture's phase
	// must survive whatever offset the file holds.
	const std::int64_t now = foldedFrom(after, in, after.audioLoopOffset, first);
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
	// The pass's first frame: in-point + offset + the frames it has already elapsed, summed exactly so a stored
	// offset that leaves the 64-bit range still advances one frame per frame elapsed. The result lands inside the
	// loop, whose range engaged() has checked against the window, so the Sample's int frame points below are in its
	// buffer.
	const std::int64_t first = foldedFrom(edits, in, edits.audioLoopOffset, elapsed);
	m_loopSample.emplace(*m_sample);
	m_loopSample->setAllPointFrames(0, static_cast<int>(m_loopSample->sampleSize()), static_cast<int>(edits.audioLoopStart),
		static_cast<int>(edits.audioLoopStart + edits.audioLoopFrames));
	m_sample = &*m_loopSample;
	m_state.setFrameIndex(static_cast<int>(first));
	m_loopMode = Sample::Loop::On;
}

} // namespace lmms
