/*
 * MpeExpressionStreamPlayback.cpp - scheduled playback of a note's MPE
 *                                   expression event streams (Q050-016)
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

/*! Q050-016, the playback half of the MPE expression event streams.
 *
 *  A note's stream (MpeExpressionStream, three axes of (tick, value) points) is
 *  read here, once per period, and each point whose FRAME falls inside the
 *  period is sent to the instrument at that offset inside it:
 *
 *    - pitch   -> MidiPitchBend, on the note's own channel, at the point's
 *                 offset, and a frequency update for the built-in synthesisers
 *                 (who never see MIDI and are driven by a note's frequency);
 *    - pressure-> MidiChannelPressure (MPE "Z");
 *    - timbre  -> MidiControlChange CC74 (MPE "Y").
 *
 *  The value a stream axis holds BEFORE its first point is the note's scalar
 *  snapshot (mpePitchCents/mpePressure/mpeTimbre), so a stream composes with a
 *  captured expression instead of erasing it, and a note with no stream takes
 *  the unchanged scalar path (sendMpeExpressionMidi). This file adds no state
 *  to the handle: it recomputes the current window from m_totalFramesPlayed, so
 *  a point is sent exactly once (the windows are half-open in FRAMES,
 *  [startFrame, startFrame + framesThisPeriod), the frame being the one
 *  mpeStreamPointOffset() sends the point at). The points are sorted, so each
 *  axis seeks to its first point in the window with a binary search instead of
 *  walking the stream's history.
 *
 *  Realtime contract (absolute): the audio thread reads the note's own vectors
 *  (no allocation), takes no lock, does no I/O and emits no Qt signal. The only
 *  work is a handful of integer/fp comparisons and the MidiEvent sends that the
 *  note-on already uses. The stream read here is the handle's OWN snapshot
 *  (round 3, include/MpeStreamSnapshot.h): Note's copy constructor took a
 *  counted reference to the note's immutable snapshot, nothing ever writes a
 *  handle's snapshot pointer while it plays, and an edit of the clip's note
 *  publishes a new snapshot instead of touching this one. TSan does not run on
 *  this box (runtime crash at thread creation); the memory-ordering argument
 *  is written out in MpeStreamSnapshot.h.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "MpeExpression.h"
#include "NotePlayHandle.h"
#include "TimePos.h"

namespace lmms
{

namespace
{

//! The stream axes, in the order the scheduler walks them.
enum StreamAxis
{
	PitchAxis = 0,
	PressureAxis = 1,
	TimbreAxis = 2,
	AxisCount = 3,
};

#ifdef LMMS_TESTING
//! Set by MpePlaybackTest through the LMMS_TESTING seam below; null in product
//! use. It counts the points the scheduling loop examines, which is how the
//! test shows a period no longer walks the stream's history.
std::size_t* s_mpeStreamPointScanCounterForTest = nullptr;

inline void noteMpeStreamPointExamined()
{
	if( s_mpeStreamPointScanCounterForTest != nullptr )
	{
		++*s_mpeStreamPointScanCounterForTest;
	}
}
#else
inline void noteMpeStreamPointExamined()
{
}
#endif

/*! The frame within the note a stream point's tick rounds to - the one place
 *  the tick-to-frame mapping is defined, so the window a point is assigned to
 *  and the offset it is sent at cannot drift apart. 64-bit throughout: on
 *  LLP64 `long` is 32 bits, and frame positions past 2^31 are real (see the
 *  header's note on mpeStreamPointOffset). */
inline std::int64_t mpeStreamPointFrame( tick_t tick, double framesPerTick )
{
	return std::llround( static_cast<double>( tick ) * framesPerTick );
}

} // namespace


#ifdef LMMS_TESTING
void NotePlayHandle::setMpeStreamPointScanCounterForTest( std::size_t* counter )
{
	s_mpeStreamPointScanCounterForTest = counter;
}
#endif


tick_t NotePlayHandle::mpeStreamTick( f_cnt_t frameWithinNote ) const
{
	const float framesPerTick = Engine::framesPerTick();
	if( framesPerTick <= 0.f )
	{
		return 0;
	}
	return static_cast<tick_t>( static_cast<double>( frameWithinNote ) / framesPerTick );
}




int NotePlayHandle::effectiveMpePitchCents() const
{
	if( !hasMpeStream() || mpeStream().pitch().empty() )
	{
		return mpePitchCents();
	}
	// The scalar snapshot is the fallback: a stream's value before its first
	// point, so a streamed note keeps the bend a capture stored.
	return mpeStream().pitchCentsAt( mpeStreamTick( m_totalFramesPlayed ), mpePitchCents() );
}




int NotePlayHandle::effectiveMpePressure() const
{
	if( !hasMpeStream() || !mpeStream().hasPressure() )
	{
		return mpePressure();
	}
	return mpeStream().pressureAt( mpeStreamTick( m_totalFramesPlayed ), mpePressure() );
}




int NotePlayHandle::effectiveMpeTimbre() const
{
	if( !hasMpeStream() || !mpeStream().hasTimbre() )
	{
		return mpeTimbre();
	}
	return mpeStream().timbreAt( mpeStreamTick( m_totalFramesPlayed ), mpeTimbre() );
}




void NotePlayHandle::sendMpeExpressionAxisEvent( int axis, int value, f_cnt_t offset )
{
	const auto time = TimePos::fromFrames( offset, Engine::framesPerTick() );
	switch( axis )
	{
		case PitchAxis:
			// A bend point is stored in cents like the scalar snapshot; the
			// instrument hears the same bend the frequency path applies. MPE's
			// default member-channel range is 48 semitones, and the scalar
			// snapshot uses the same range (MpeNoteExpression::MaxPitchCents).
			m_instrumentTrack->processOutEvent(
				MidiEvent( MidiPitchBend, midiChannel(),
					MpeExpression::bendForPitchCents( value, MpeExpression::DefaultBendRangeSemitones ) ),
				time, offset );
			break;

		case PressureAxis:
			m_instrumentTrack->processMpeExpressionOutEvent(
				MidiEvent( MidiChannelPressure, midiChannel(), value ), time, offset );
			break;

		case TimbreAxis:
			m_instrumentTrack->processMpeExpressionOutEvent(
				MidiEvent( MidiControlChange, midiChannel(), MpeTimbreController, value ),
				time, offset );
			break;

		default:
			break;
	}
}




std::optional<f_cnt_t> NotePlayHandle::mpeStreamPointOffset( tick_t tick, f_cnt_t startFrame,
	f_cnt_t framesThisPeriod, f_cnt_t periodStart, double framesPerTick )
{
	// 64-bit throughout (see the header): on LLP64 `long` is 32 bits, so the
	// old std::lround/`long` spelling truncated frame positions past 2^31.
	const std::int64_t frame = mpeStreamPointFrame( tick, framesPerTick );
	std::int64_t delta = frame - static_cast<std::int64_t>( startFrame );
	// A point is assigned to a period by this frame (scheduleMpeStreamAxis), so
	// for every point the window contains the delta lies in
	// [0, framesThisPeriod). The two tests below are what makes this pure
	// function honest for any input the scheduler might hand it: a frame before
	// the period's first one is clamped to its start, and a frame at or past its
	// end is "not in this period".
	if( delta < 0 )
	{
		delta = 0;
	}
	if( delta >= static_cast<std::int64_t>( framesThisPeriod ) )
	{
		return std::nullopt;
	}
	return periodStart + static_cast<f_cnt_t>( delta );
}




void NotePlayHandle::scheduleMpeStreamAxis( const std::vector<MpeExpressionPoint>* points,
	int axis, int base, bool firstPeriod, f_cnt_t startFrame, tick_t startTick,
	f_cnt_t framesThisPeriod, f_cnt_t periodStart, float framesPerTick )
{
	if( points->empty() )
	{
		return;
	}

	// Establish the value the axis holds at tick 0 when the first point is
	// later: the scalar snapshot. When the first point sits at 0 the loop below
	// sends it, so no duplicate is emitted.
	if( firstPeriod && points->front().tick > 0 )
	{
		sendMpeExpressionAxisEvent( axis, base, periodStart );
	}

	// Points are assigned to a period by the FRAME their tick rounds to and by
	// the period's own frame bounds, [startFrame, startFrame + framesThisPeriod).
	// A window in ticks cannot express that: converted from these bounds it is
	// empty whenever a period is shorter than one tick, and a point at tick 0
	// then fell out of the note's first period entirely (new-p20-83).
	const std::int64_t start = static_cast<std::int64_t>( startFrame );
	const std::int64_t end = start + static_cast<std::int64_t>( framesThisPeriod );

	// Seek to this period's first point instead of walking the stream from its
	// start: the points are sorted (MpeExpressionStream::setPitch sorts them),
	// so lower_bound lands in O(log n) comparisons and past points are never
	// visited. The truncated tick of startFrame is at or before the first point
	// whose frame the period contains, so the seek never skips one. The audio
	// thread must not pay for the stream's whole history on every period
	// (new-p20-84).
	auto point = std::lower_bound( points->begin(), points->end(), startTick,
		[]( const MpeExpressionPoint& candidate, tick_t tick )
		{
			return candidate.tick < tick;
		} );
	for( ; point != points->end(); ++point )
	{
		const std::int64_t frame = mpeStreamPointFrame( point->tick, framesPerTick );
		if( frame >= end )
		{
			break;	// sorted: every later point is later still
		}
		noteMpeStreamPointExamined();
		if( frame < start )
		{
			// The frame belongs to an earlier period, where it was already
			// sent: the seek names at most one such candidate per period.
			continue;
		}
		// The offset is mpeStreamPointOffset()'s answer, not a second copy of
		// its arithmetic here, so the two can never disagree. The pre-filter
		// above already confined `frame` to this period, so absence here
		// would mean the two windows drifted apart; skip rather than forward
		// an unchecked offset (new-p20-91).
		const auto offset = mpeStreamPointOffset( point->tick, startFrame, framesThisPeriod,
			periodStart, framesPerTick );
		if( !offset.has_value() )
		{
			continue;
		}
		sendMpeExpressionAxisEvent( axis, point->value, offset.value() );
	}
}




void NotePlayHandle::scheduleMpeExpressionStream( f_cnt_t framesThisPeriod )
{
	if( !hasMpeStream() || framesThisPeriod == 0 )
	{
		return;
	}

	const float framesPerTick = Engine::framesPerTick();
	if( framesPerTick <= 0.f )
	{
		return;
	}

	const MpeExpressionStream& stream = mpeStream();
	const bool firstPeriod = ( m_totalFramesPlayed == 0 );
	const f_cnt_t startFrame = m_totalFramesPlayed;
	// The note starts `offset()` frames into its first period and at frame 0 of
	// every later one, exactly like the note-on's own offset.
	const f_cnt_t periodStart = firstPeriod ? offset() : 0;
	// The period's FRAME bounds decide which points it sends: the window is
	// [m_totalFramesPlayed, m_totalFramesPlayed + framesThisPeriod). The seek
	// bound is the tick that frame sits at - at or before the first point the
	// window contains.
	const tick_t startTick = mpeStreamTick( startFrame );

	scheduleMpeStreamAxis( &stream.pitch(), PitchAxis, mpePitchCents(), firstPeriod, startFrame,
		startTick, framesThisPeriod, periodStart, framesPerTick );
	scheduleMpeStreamAxis( &stream.pressure(), PressureAxis, mpePressure(), firstPeriod, startFrame,
		startTick, framesThisPeriod, periodStart, framesPerTick );
	scheduleMpeStreamAxis( &stream.timbre(), TimbreAxis, mpeTimbre(), firstPeriod, startFrame,
		startTick, framesThisPeriod, periodStart, framesPerTick );

	// Built-in synthesisers are tuned from m_frequency per period, so a
	// streamed pitch curve retunes them from the next period's update. The
	// sample-accurate part is the bend event above, which a MIDI consumer sees.
	if( stream.hasPitch() )
	{
		setFrequencyUpdate();
	}
}

} // namespace lmms
