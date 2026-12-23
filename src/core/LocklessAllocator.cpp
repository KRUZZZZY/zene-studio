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
#include <cstdint>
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

	m_blockState = new std::atomic_int[m_capacity];
	std::fill(m_blockState, m_blockState + m_capacity, BlockFree);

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
	delete[] m_blockState;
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
				const size_t index = SIZEOF_SET * set + bit;
				// The bit is taken before the ownership word says "in use": a
				// stale free of this block is then rejected by that word, never
				// by the bit, so it cannot unpick the new owner.
				m_blockState[index].store( BlockInUse );
				return m_pool + index * m_elementSize;
			}
		}
	}
}




void LocklessAllocator::free( void * ptr )
{
	size_t index = 0;
	if( !blockIndex( ptr, index ) )
	{
		fprintf( stderr, "LocklessAllocator: Invalid pointer\n" );
		return;
	}
	int expected = BlockInUse;
	if ( !m_blockState[index].compare_exchange_strong(expected, BlockFree) )
	{
		fprintf( stderr, "LocklessAllocator: Block not in use\n" );
		return;
	}
	releaseBlock( index );
}


// A free that has to destroy the block's object first runs in two steps, so the
// destructor only ever sees a block this caller owns and the block cannot be
// handed to alloc() while that destructor runs: claimFree() takes the ownership
// (in use -> destroying), the caller destroys, finishFree() releases it.
//
// The ownership is one word per block on purpose. The first shape of this fix
// kept an in-use bitmap and a claim bitmap apart, and finishFree() had to clear
// two words in some order: whichever order it chose, one of the two states was
// briefly wrong, and a block reused in that gap met the previous owner's claim,
// which rejected the new owner's valid free and leaked the block. One
// compare-exchange per transition leaves no such gap: the block only becomes
// allocatable after its ownership is free again.
bool LocklessAllocator::claimFree( void * ptr )
{
	size_t index = 0;
	if( !blockIndex( ptr, index ) )
	{
		fprintf( stderr, "LocklessAllocator: Invalid pointer\n" );
		return false;
	}
	int expected = BlockInUse;
	if ( m_blockState[index].compare_exchange_strong(expected, BlockDestroying) )
	{
		return true;
	}
	if ( expected == BlockFree )
	{
		fprintf( stderr, "LocklessAllocator: Block not in use\n" );
	}
	// else: another free of this block is still destroying its object.
	return false;
}


void LocklessAllocator::finishFree( void * ptr )
{
	size_t index = 0;
	if( !blockIndex( ptr, index ) )
	{
		return;
	}
	int expected = BlockDestroying;
	if ( !m_blockState[index].compare_exchange_strong(expected, BlockFree) )
	{
		return;
	}
	if ( m_releaseStepHook != nullptr )
	{
		m_releaseStepHook( *this, ptr );
	}
	releaseBlock( index );
}


void LocklessAllocator::releaseBlock( size_t index )
{
	size_t set = index / SIZEOF_SET;
	int mask = 1 << ( index % SIZEOF_SET );
	// Last step, on purpose: the block becomes allocatable only once its
	// ownership is free, so a new owner never meets the previous owner's claim.
	m_freeState[set].fetch_and(~mask);
	++m_available;
}


bool LocklessAllocator::blockIndex( const void * ptr, size_t & index ) const
{
	// Validate the candidate as an integer address before computing any
	// offset: nullptr and foreign pointers do not belong to m_pool's array,
	// so subtracting m_pool from them would be undefined behaviour. The
	// constructor rejects dimensions whose pool byte count would overflow
	// size_t or outgrow ptrdiff_t addressing, so poolSize and the unsigned
	// differences below cannot wrap for a pool this allocator actually built.
	const auto address = reinterpret_cast<std::uintptr_t>( ptr );
	const auto poolAddress = reinterpret_cast<std::uintptr_t>( m_pool );
	const size_t poolSize = m_capacity * m_elementSize;
	if( address < poolAddress || address - poolAddress >= poolSize
		|| ( address - poolAddress ) % m_elementSize )
	{
		return false;
	}
	index = ( address - poolAddress ) / m_elementSize;
	return true;
}


} // namespace lmms
