/*
 * LocklessAllocatorPointerTest.cpp
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio.
 *
 * Zene Studio is free software; you can redistribute it and/or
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
 * License along with this program.  If not, see
 * <https://www.gnu.org/licenses/>.
 *
 */

#include "LocklessAllocator.h"

#include <QObject>
#include <QtTest>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

namespace
{

constexpr std::size_t kBlockCount = 32;
constexpr std::size_t kElementSize = 16;

std::uintptr_t addressOf( const void * ptr )
{
	return reinterpret_cast<std::uintptr_t>( ptr );
}

std::vector<void *> allocateBlocks( lmms::LocklessAllocator & allocator, std::size_t count )
{
	std::vector<void *> blocks;
	for( std::size_t index = 0; index < count; ++index )
	{
		if( void * block = allocator.alloc() )
		{
			blocks.push_back( block );
		}
	}
	return blocks;
}

void freeBlocks( lmms::LocklessAllocator & allocator, const std::vector<void *> & blocks )
{
	for( void * block : blocks )
	{
		allocator.free( block );
	}
}

std::uintptr_t poolAddress( const std::vector<void *> & blocks )
{
	const auto lowest = std::min_element( blocks.begin(), blocks.end(),
		[]( const void * lhs, const void * rhs ) { return addressOf( lhs ) < addressOf( rhs ); } );
	return addressOf( *lowest );
}

std::set<std::uintptr_t> blockAddresses( const std::vector<void *> & blocks )
{
	std::set<std::uintptr_t> addresses;
	for( const void * block : blocks )
	{
		addresses.insert( addressOf( block ) );
	}
	return addresses;
}

bool setsAreDisjoint( const std::vector<void *> & lhs, const std::vector<void *> & rhs )
{
	const auto lhsAddresses = blockAddresses( lhs );
	for( const void * block : rhs )
	{
		if( lhsAddresses.count( addressOf( block ) ) )
		{
			return false;
		}
	}
	return true;
}

void * pointerAt( std::uintptr_t address )
{
	return reinterpret_cast<void *>( address );
}

} // namespace

class LocklessAllocatorPointerTest : public QObject
{
	Q_OBJECT
private slots:
	void everyBlockAllocatesAndAFreedBlockComesBack()
	{
		lmms::LocklessAllocator allocator( kBlockCount, kElementSize );
		const auto blocks = allocateBlocks( allocator, kBlockCount );
		QCOMPARE( blocks.size(), kBlockCount );
		QCOMPARE( blockAddresses( blocks ).size(), kBlockCount );
		QVERIFY( allocator.alloc() == nullptr );

		const auto expectedReuse = blocks.back();
		allocator.free( expectedReuse );
		QCOMPARE( addressOf( allocator.alloc() ), addressOf( expectedReuse ) );

		freeBlocks( allocator, blocks );
	}

	void freeingAnUnusedBlockDoesNotCreateCapacity()
	{
		lmms::LocklessAllocator allocator( kBlockCount, kElementSize );
		const auto block = allocator.alloc();
		QVERIFY( block != nullptr );
		allocator.free( block );
		allocator.free( block );

		const auto blocks = allocateBlocks( allocator, kBlockCount );
		QCOMPARE( blocks.size(), kBlockCount );
		QCOMPARE( blockAddresses( blocks ).size(), kBlockCount );
		freeBlocks( allocator, blocks );
	}

	// free() must reject a pointer that does not name one of its pool
	// blocks without subtracting pointers from different objects: that
	// subtraction is undefined behaviour before any check can run. The
	// invalid attempts below therefore go through integer addresses, and
	// the allocator state afterwards proves none of them freed a block.
	void invalidPointersAreRejectedWithoutTouchingAllocationState()
	{
		lmms::LocklessAllocator allocator( kBlockCount, kElementSize );
		const auto blocks = allocateBlocks( allocator, kBlockCount );
		QCOMPARE( blocks.size(), kBlockCount );
		const std::uintptr_t pool = poolAddress( blocks );

		const std::vector<void *> heldBlocks( blocks.begin(), blocks.begin() + 4 );
		for( std::size_t index = heldBlocks.size(); index < blocks.size(); ++index )
		{
			allocator.free( blocks[index] );
		}

		std::vector<char> foreignBlock( kElementSize * 4 );
		char stackBlock[kElementSize * 4] = {};
		const std::uintptr_t poolSize = kBlockCount * kElementSize;
		allocator.free( foreignBlock.data() );
		allocator.free( stackBlock );
		allocator.free( nullptr );
		allocator.free( pointerAt( pool - kElementSize ) );
		allocator.free( pointerAt( pool + poolSize ) );
		allocator.free( pointerAt( pool + poolSize + kElementSize ) );
		allocator.free( pointerAt( pool + 1 ) );
		allocator.free( pointerAt( pool + kElementSize / 2 ) );

		const auto remainingBlocks = allocateBlocks( allocator, kBlockCount );
		QCOMPARE( remainingBlocks.size(), kBlockCount - heldBlocks.size() );
		QVERIFY( setsAreDisjoint( heldBlocks, remainingBlocks ) );
		QVERIFY( allocator.alloc() == nullptr );

		freeBlocks( allocator, heldBlocks );
		freeBlocks( allocator, remainingBlocks );
	}

	// claimFree() and finishFree() share the same address validation as
	// free(), so a foreign or null pointer must be rejected there too
	// without subtracting it from the pool.
	void twoPhaseFreeRejectsInvalidPointersWithoutClaiming()
	{
		lmms::LocklessAllocator allocator( kBlockCount, kElementSize );
		const auto block = allocator.alloc();
		QVERIFY( block != nullptr );
		char foreignBlock[kElementSize] = {};

		QVERIFY( !allocator.claimFree( nullptr ) );
		QVERIFY( !allocator.claimFree( foreignBlock ) );
		allocator.finishFree( nullptr );
		allocator.finishFree( foreignBlock );

		// The block is still owned by this caller: the two-phase free succeeds
		// and returns it to the pool, which alloc() hands back unchanged.
		QVERIFY( allocator.claimFree( block ) );
		allocator.finishFree( block );
		QCOMPARE( addressOf( allocator.alloc() ), addressOf( block ) );

		allocator.free( block );
	}
};

QTEST_GUILESS_MAIN( LocklessAllocatorPointerTest )
#include "LocklessAllocatorPointerTest.moc"
