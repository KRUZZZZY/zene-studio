/*
 * LocklessAllocator.cpp - allocator with lockless alloc and free
 *
 * Copyright (c) 2016 Javier Serrano Polo <javier@jasp.net>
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

#include "LocklessAllocator.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <stdexcept>

#include "lmmsconfig.h"

#ifndef LMMS_BUILD_WIN32
#include <strings.h>
#endif

namespace lmms
{

static const size_t SIZEOF_SET = sizeof( int ) * 8;


static size_t align( size_t size, size_t alignment )
{
	size_t misalignment = size % alignment;
	if( misalignment )
	{
		if( size > std::numeric_limits<size_t>::max() - ( alignment - misalignment ) )
		{
			throw std::length_error{"LocklessAllocator dimensions overflow"};
		}
		size += alignment - misalignment;
	}
	return size;
}




LocklessAllocator::LocklessAllocator( size_t nmemb, size_t size )
{
	if ( size == 0 ) { throw std::invalid_argument{"element size must be greater than zero"}; }

	m_capacity = align( nmemb, SIZEOF_SET );
	m_elementSize = align( size, sizeof( void * ) );

	// The pool must be addressable by free(), which computes offsets as ptrdiff_t.
	// m_elementSize is non-zero here, so the division cannot fail.
	const size_t maxPoolSize = static_cast<size_t>( std::numeric_limits<ptrdiff_t>::max() );
	if( m_capacity > maxPoolSize / m_elementSize )
	{
		throw std::length_error{"LocklessAllocator dimensions overflow"};
	}

	m_pool = new char[m_capacity * m_elementSize];

	m_freeStateSets = m_capacity / SIZEOF_SET;
	m_freeState = new std::atomic_int[m_freeStateSets];
	std::fill(m_freeState, m_freeState + m_freeStateSets, 0);

	m_claimState = new std::atomic_int[m_freeStateSets];
	std::fill(m_claimState, m_claimState + m_freeStateSets, 0);

	m_available = m_capacity;
	m_startIndex = 0;
}




LocklessAllocator::~LocklessAllocator()
{
	if (m_available != m_capacity)
	{
		fprintf( stderr, "LocklessAllocator: "
				"Destroying with elements still allocated\n" );
	}

	delete[] m_pool;
	delete[] m_freeState;
	delete[] m_claimState;
}




#ifdef LMMS_BUILD_WIN32
static int ffs( int i )
{
	if( !i )
	{
		return 0;
	}
	for( int j = 0;; )
	{
		if( i & 1 << j++ )
		{
			return j;
		}
	}
}
#endif




void * LocklessAllocator::alloc()
{
	// Some of these CAS loops could probably use relaxed atomics, as discussed
	// in http://en.cppreference.com/w/cpp/atomic/atomic/compare_exchange.
	// Let's use sequentially-consistent ops to be safe for now.
	auto available = m_available.load();
	do
	{
		if( !available )
		{
			return nullptr;
		}
	}
	while (!m_available.compare_exchange_weak(available, available - 1));

	const size_t startIndex = m_startIndex++ % m_freeStateSets;
	for (size_t set = startIndex;; set = ( set + 1 ) % m_freeStateSets)
	{
		for (int freeState = m_freeState[set]; freeState != -1;)
		{
			int bit = ffs( ~freeState ) - 1;
			if (m_freeState[set].compare_exchange_weak(freeState,
							freeState | 1 << bit ) )
			{
				return m_pool + ( SIZEOF_SET * set + bit )
								* m_elementSize;
			}
		}
	}
}




void LocklessAllocator::free( void * ptr )
{
	size_t offset = 0;
	if( !blockIndex( ptr, offset ) )
	{
		fprintf( stderr, "LocklessAllocator: Invalid pointer\n" );
		return;
	}
	size_t set = offset / SIZEOF_SET;
	int bit = offset % SIZEOF_SET;
	int mask = 1 << bit;
	if ( !( m_freeState[set].fetch_and(~mask) & mask ) )
	{
		fprintf( stderr, "LocklessAllocator: Block not in use\n" );
		return;
	}
	++m_available;
}


// A free that has to destroy the block's object first runs in two steps, so the
// destructor only ever sees a block this caller owns and the block cannot be
// handed to alloc() while that destructor runs: claimFree() takes the claim,
// the caller destroys, finishFree() returns the block. The in-use bit stays set
// until finishFree(), which is what keeps alloc() away from a block whose
// object is still being destroyed.
bool LocklessAllocator::claimFree( void * ptr )
{
	size_t offset = 0;
	if( !blockIndex( ptr, offset ) )
	{
		fprintf( stderr, "LocklessAllocator: Invalid pointer\n" );
		return false;
	}
	size_t set = offset / SIZEOF_SET;
	int mask = 1 << ( offset % SIZEOF_SET );
	if ( m_claimState[set].fetch_or(mask) & mask )
	{
		// Another free of this block is still destroying its object.
		return false;
	}
	if ( !( m_freeState[set].load() & mask ) )
	{
		m_claimState[set].fetch_and(~mask);
		fprintf( stderr, "LocklessAllocator: Block not in use\n" );
		return false;
	}
	return true;
}


void LocklessAllocator::finishFree( void * ptr )
{
	size_t offset = 0;
	if( !blockIndex( ptr, offset ) )
	{
		return;
	}
	size_t set = offset / SIZEOF_SET;
	int mask = 1 << ( offset % SIZEOF_SET );
	m_freeState[set].fetch_and(~mask);
	++m_available;
	if ( m_releaseStepHook != nullptr )
	{
		m_releaseStepHook( *this, ptr );
	}
	m_claimState[set].fetch_and(~mask);
}


bool LocklessAllocator::blockIndex( const void * ptr, size_t & index ) const
{
	ptrdiff_t diff = (const char *)ptr - m_pool;
	if( diff < 0 || diff % (ptrdiff_t)m_elementSize )
	{
		return false;
	}
	size_t offset = (size_t)diff / m_elementSize;
	if( offset >= m_capacity )
	{
		return false;
	}
	index = offset;
	return true;
}


} // namespace lmms
