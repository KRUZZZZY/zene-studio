/*
 * LocklessAllocator.h - allocator with lockless alloc and free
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

#ifndef LMMS_LOCKLESS_ALLOCATOR_H
#define LMMS_LOCKLESS_ALLOCATOR_H

#include <atomic>
#include <cstddef>


namespace lmms
{


class LocklessAllocator
{
public:
	LocklessAllocator( size_t nmemb, size_t size );
	virtual ~LocklessAllocator();
	void * alloc();
	void free( void * ptr );

	//! Two-phase free for a caller that has to run the block's destructor.
	//! claimFree() validates the pointer and takes the block's ownership for the
	//! caller (in use -> destroying); only the caller that made that transition
	//! may destroy the block's object. finishFree() releases the ownership and
	//! only then returns the block to alloc(), so a block is never allocatable
	//! while a claim on it is outstanding and a new owner can never meet the
	//! previous owner's claim. Both transitions are one compare-exchange on the
	//! block's own ownership word, so neither can be observed half-done.
	//! claimFree() answers false - and changes nothing - for a pointer that is not
	//! one of this pool's blocks, for a block that is not in use, and for a block
	//! whose free is already in progress; a duplicate free therefore never
	//! reaches a destructor.
	bool claimFree( void * ptr );
	void finishFree( void * ptr );

	//! Test seam, needed because the release step is a single call: a test can
	//! only interleave an allocation "while the old free is finishing" if the
	//! free reports that moment. The hook runs inside finishFree(), after the
	//! caller's ownership of the block is released and before the block returns
	//! to alloc(); it must not throw. Null in the product, and the free path only
	//! loads the pointer (no allocation, lock, wait or log).
	using ReleaseStepHook = void (*)( LocklessAllocator & allocator, void * block );
	void setReleaseStepHook( ReleaseStepHook hook ) { m_releaseStepHook = hook; }


private:
	//! Index of the block ptr addresses, or false when ptr is not one of them.
	bool blockIndex( const void * ptr, size_t & index ) const;

	//! One word per block, moved between these states by a single
	//! compare-exchange. A separate in-use bitmap and claim bitmap (the first
	//! shape of this fix) could hand a block out while its old claim was still
	//! set, so the new owner's free was rejected and the block leaked.
	enum BlockState : int
	{
		BlockFree = 0,       //!< allocatable
		BlockInUse = 1,      //!< handed out by alloc()
		BlockDestroying = 2, //!< claimed by claimFree(); its destructor runs
	};

	//! Clears the block's in-use bit and counts it. The caller has already set
	//! its state to BlockFree, so the block becomes allocatable only now - after
	//! the previous owner's claim is gone.
	void releaseBlock( size_t index );

	char * m_pool;
	size_t m_capacity;
	size_t m_elementSize;

	std::atomic_int * m_freeState;
	//! Ownership of every block: BlockState, one word per block.
	std::atomic_int * m_blockState;
	size_t m_freeStateSets;

	std::atomic_size_t m_available;
	std::atomic_size_t m_startIndex;

	ReleaseStepHook m_releaseStepHook = nullptr;

} ;




template<typename T>
class LocklessAllocatorT : private LocklessAllocator
{
public:
	LocklessAllocatorT( size_t nmemb ) :
		LocklessAllocator( nmemb, sizeof( T ) )
	{
	}

	~LocklessAllocatorT() override = default;

	T * alloc()
	{
		return (T *)LocklessAllocator::alloc();
	}

	void free( T * ptr )
	{
		LocklessAllocator::free( ptr );
	}

	bool claimFree( T * ptr )
	{
		return LocklessAllocator::claimFree( ptr );
	}

	void finishFree( T * ptr )
	{
		LocklessAllocator::finishFree( ptr );
	}

} ;


} // namespace lmms

#endif // LMMS_LOCKLESS_ALLOCATOR_H
