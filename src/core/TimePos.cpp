/*
 * TimePos.cpp - Class that encapsulates the position of a note/event in terms of
 *   its bar, beat and tick.
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net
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

#include "TimePos.h"

#include <cstdint>
#include <limits>
#include <stdexcept>

#include "MeterModel.h"

namespace lmms
{

namespace
{

//! The tick a bar and tick pair asks for, clamped to the range a position can
//! hold. The product and the sum run in 64 bits because they do not fit the
//! signed tick type for a large bar: that overflow is undefined, and the value
//! left behind is a position nobody asked for. A pair outside the range has no
//! exact position, so it takes the nearest one it does have - the same
//! saturation Note::quantized() answers a round-up past the tick limit with.
tick_t ticksForBarAndTick( const bar_t bar, const tick_t ticks, const tick_t barTicks )
{
	const std::int64_t requested = static_cast<std::int64_t>( bar ) * barTicks + ticks;
	if ( requested > std::numeric_limits<tick_t>::max() )
	{
		return std::numeric_limits<tick_t>::max();
	}
	if ( requested < std::numeric_limits<tick_t>::min() )
	{
		return std::numeric_limits<tick_t>::min();
	}
	return static_cast<tick_t>( requested );
}

} // namespace

TimeSig::TimeSig( int num, int denom ) :
	m_num(num),
	m_denom(denom)
{
	if ( num <= 0 || denom <= 0 )
	{
		throw std::invalid_argument( "Time signature numerator and denominator must be positive" );
	}
}

TimeSig::TimeSig( const MeterModel &model ) :
	m_num(model.getNumerator()),
	m_denom(model.getDenominator())
{
}

TimePos::TimePos( const bar_t bar, const tick_t ticks ) :
	m_ticks( ticksForBarAndTick( bar, ticks, s_ticksPerBar ) )
{
}

TimePos::TimePos( const tick_t ticks ) :
	m_ticks( ticks )
{
}

TimePos TimePos::quantize(float bars, bool forceRoundDown) const
{
	// A grid under one tick has no positions to snap to: zero or negative bars,
	// a count that truncates to zero ticks, or NaN. Checked on the float, before
	// the int conversion, so the divisions below never see a zero interval.
	const float gridTicks = s_ticksPerBar * bars;
	if ( !( gridTicks >= 1.f ) )
	{
		return *this;
	}
	//The intervals we should snap to, our new position should be a factor of this
	int interval = gridTicks;
	//The lower position we could snap to
	int lowPos = m_ticks / interval;
	//Offset from the lower position
	int offset = m_ticks % interval;
	//1 if we should snap up, 0 if we shouldn't
	// Ternary expression is making sure that the snap happens in the direction to
	// the right even if m_ticks is negative and the offset is exactly half-way
	// More details on issue #5840 and PR #5847
	int snapUp = forceRoundDown || ((2 * offset) == -interval)
		? 0
		: (2 * offset) / interval;

	return (lowPos + snapUp) * interval;
}

} // namespace lmms
