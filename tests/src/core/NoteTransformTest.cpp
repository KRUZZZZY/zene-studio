/*
 * NoteTransformTest.cpp - search/transform operations over note events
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

//! Every assertion here is on the exact resulting note set - the keys,
//! positions or velocities of the notes the operation touched. "Something
//! changed" is not tested anywhere, and a transform that silently did nothing
//! fails the count assertions.

#include <QtTest>

#include <QString>
#include <QStringList>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "Note.h"
#include "NoteTransform.h"

using namespace lmms;

namespace
{

//! Owns the notes the tests manipulate and keeps the view in sync.
class NoteTable
{
public:
	Note* add( int key, int pos, int length, int volume )
	{
		m_owned.emplace_back( new Note( TimePos( length ), TimePos( pos ), key,
			static_cast<volume_t>( volume ), DefaultPanning ) );
		m_view.push_back( m_owned.back().get() );
		return m_owned.back().get();
	}

	const NoteVector& vector() const { return m_view; }
	NoteVector& vector() { return m_view; }

private:
	std::vector<std::unique_ptr<Note>> m_owned;
	NoteVector m_view;
};

QString dump( const std::vector<int>& values )
{
	QStringList parts;
	for( int v : values ) { parts << QString::number( v ); }
	return parts.join( ',' );
}

std::vector<int> keysOf( const NoteVector& notes )
{
	std::vector<int> out;
	for( const Note* n : notes ) { out.push_back( n->key() ); }
	return out;
}

std::vector<int> positionsOf( const NoteVector& notes )
{
	std::vector<int> out;
	for( const Note* n : notes ) { out.push_back( n->pos() ); }
	return out;
}

std::vector<int> volumesOf( const NoteVector& notes )
{
	std::vector<int> out;
	for( const Note* n : notes ) { out.push_back( n->getVolume() ); }
	return out;
}

/*! The position a note at \a pos ends at after quantizeNotes() with a seeded
 *  humanise. A FRESH note per call, because the draw is part of the note's own
 *  identity (its pitch and length) and of the grid slot it is taken to. */
tick_t humanisedPosition( tick_t pos, tick_t grid, NoteTransform::QuantizeMode mode,
	tick_t span, uint32_t seed )
{
	NoteTable t;
	Note* note = t.add( 60, pos, 24, 100 );
	NoteTransform::QuantizeOptions options;
	options.grid = grid;
	options.mode = mode;
	options.humaniseTicks = span;
	options.seed = seed;
	NoteTransform::quantizeNotes( t.vector(), options );
	return note->pos().getTicks();
}

/*! Whether \a moved honours the humanise's documented contract: at most \a span
 *  from where the grid put it (\a target), never before tick 0 and never past
 *  the last tick the tick type can hold. */
bool insideHumaniseBound( tick_t moved, tick_t target, tick_t span )
{
	const std::int64_t low = std::max<std::int64_t>( 0, static_cast<std::int64_t>( target ) - span );
	const std::int64_t high = std::min<std::int64_t>(
		static_cast<std::int64_t>( std::numeric_limits<tick_t>::max() ),
		static_cast<std::int64_t>( target ) + span );
	return static_cast<std::int64_t>( moved ) >= low
		&& static_cast<std::int64_t>( moved ) <= high;
}

//! The pitch classes a filter selects, identified by key.
std::vector<int> selectedKeys( const NoteVector& notes, const NoteTransform::Filter& f )
{
	return keysOf( NoteTransform::select( notes, f ) );
}

const std::vector<int> CMajor{ 0, 2, 4, 5, 7, 9, 11 };

} // namespace


class NoteTransformTest : public QObject
{
	Q_OBJECT
private slots:
	//! The fixture the rest of the file works on, so a later failure cannot be
	//! blamed on a mis-built table.
	void fixtureIsWhatTheOtherSlotsAssume()
	{
		NoteTable t;
		t.add( 60, 0, 96, 100 );
		t.add( 61, 48, 96, 80 );
		t.add( 67, 96, 96, 120 );
		t.add( 72, 192, 96, 60 );

		QCOMPARE( dump( keysOf( t.vector() ) ), QString( "60,61,67,72" ) );
		QCOMPARE( dump( positionsOf( t.vector() ) ), QString( "0,48,96,192" ) );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "100,80,120,60" ) );

		// the default filter matches everything, in order
		NoteTransform::Filter all;
		QCOMPARE( dump( selectedKeys( t.vector(), all ) ), QString( "60,61,67,72" ) );
	}

	void selectByKeyVelocityAndPosition()
	{
		NoteTable t;
		t.add( 60, 0, 96, 100 );
		t.add( 61, 48, 96, 80 );
		t.add( 67, 96, 96, 120 );
		t.add( 72, 192, 96, 60 );

		NoteTransform::Filter keyRange;
		keyRange.useKeyRange = true;
		keyRange.minKey = 60;
		keyRange.maxKey = 61;
		QCOMPARE( dump( selectedKeys( t.vector(), keyRange ) ), QString( "60,61" ) );

		NoteTransform::Filter velocityRange;
		velocityRange.useVelocityRange = true;
		velocityRange.minVelocity = 90;
		velocityRange.maxVelocity = 200;
		QCOMPARE( dump( selectedKeys( t.vector(), velocityRange ) ), QString( "60,67" ) );

		NoteTransform::Filter positionRange;
		positionRange.usePositionRange = true;
		positionRange.minPos = 48;
		positionRange.maxPos = 96;
		QCOMPARE( dump( selectedKeys( t.vector(), positionRange ) ), QString( "61,67" ) );

		// clauses combine with AND
		NoteTransform::Filter both = keyRange;
		both.useVelocityRange = true;
		both.minVelocity = 90;
		both.maxVelocity = 200;
		QCOMPARE( dump( selectedKeys( t.vector(), both ) ), QString( "60" ) );

		// a single note can be named exactly
		NoteTransform::Filter exact;
		exact.usePositionRange = true;
		exact.minPos = exact.maxPos = 96;
		exact.useKeyRange = true;
		exact.minKey = exact.maxKey = 67;
		QCOMPARE( dump( selectedKeys( t.vector(), exact ) ), QString( "67" ) );

		// range bounds are inclusive
		NoteTransform::Filter inclusive;
		inclusive.useVelocityRange = true;
		inclusive.minVelocity = 60;
		inclusive.maxVelocity = 80;
		QCOMPARE( dump( selectedKeys( t.vector(), inclusive ) ), QString( "61,72" ) );

		// an empty selection stays empty
		NoteTransform::Filter none;
		none.useKeyRange = true;
		none.minKey = 100;
		none.maxKey = 110;
		QCOMPARE( dump( selectedKeys( t.vector(), none ) ), QString() );
	}

	void selectByScaleMembership()
	{
		NoteTable t;
		t.add( 60, 0, 96, 100 );	// C  - in C major
		t.add( 61, 48, 96, 80 );	// C# - out
		t.add( 67, 96, 96, 120 );	// G  - in
		t.add( 72, 192, 96, 60 );	// C  - in

		NoteTransform::Filter inScale;
		inScale.scaleMatch = NoteTransform::ScaleMatch::InScale;
		inScale.scaleDegrees = CMajor;
		QCOMPARE( dump( selectedKeys( t.vector(), inScale ) ), QString( "60,67,72" ) );

		NoteTransform::Filter outOfScale = inScale;
		outOfScale.scaleMatch = NoteTransform::ScaleMatch::OutOfScale;
		QCOMPARE( dump( selectedKeys( t.vector(), outOfScale ) ), QString( "61" ) );

		// the same pitch class in another octave is the same member
		NoteTable octaves;
		octaves.add( 60, 0, 96, 100 );
		octaves.add( 84, 24, 96, 100 );
		octaves.add( 49, 48, 96, 100 );	// C# below middle C
		QCOMPARE( dump( selectedKeys( octaves.vector(), inScale ) ), QString( "60,84" ) );

		// degrees are taken modulo 12, in either direction
		std::vector<int> wrapped{ 12, -1, 0, 2 };
		QCOMPARE( dump( NoteTransform::pitchClasses( wrapped ) ), QString( "0,2,11" ) );

		NoteTransform::Filter chromatic;
		chromatic.scaleMatch = NoteTransform::ScaleMatch::InScale;
		chromatic.scaleDegrees = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
		QCOMPARE( dump( selectedKeys( t.vector(), chromatic ) ), QString( "60,61,67,72" ) );

		// an empty scale matches nothing, in both directions
		NoteTransform::Filter empty = inScale;
		empty.scaleDegrees.clear();
		QCOMPARE( dump( selectedKeys( t.vector(), empty ) ), QString() );
		empty.scaleMatch = NoteTransform::ScaleMatch::OutOfScale;
		QCOMPARE( dump( selectedKeys( t.vector(), empty ) ), QString() );
	}

	void invertSelectsTheComplement()
	{
		NoteTable t;
		t.add( 60, 0, 96, 100 );
		t.add( 61, 48, 96, 80 );
		t.add( 67, 96, 96, 120 );
		t.add( 72, 192, 96, 60 );

		NoteTransform::Filter keyRange;
		keyRange.useKeyRange = true;
		keyRange.minKey = 60;
		keyRange.maxKey = 61;
		keyRange.invert = true;
		QCOMPARE( dump( selectedKeys( t.vector(), keyRange ) ), QString( "67,72" ) );

		// an inverted empty filter selects nothing
		NoteTransform::Filter all;
		all.invert = true;
		QCOMPARE( dump( selectedKeys( t.vector(), all ) ), QString() );

		// and an inverted scale filter is the "out of key" selection
		NoteTransform::Filter inScale;
		inScale.scaleMatch = NoteTransform::ScaleMatch::InScale;
		inScale.scaleDegrees = CMajor;
		inScale.invert = true;
		QCOMPARE( dump( selectedKeys( t.vector(), inScale ) ), QString( "61" ) );
	}

	void transposeClampsToTheMidiRange()
	{
		NoteTable t;
		Note* a = t.add( 60, 0, 96, 100 );
		Note* b = t.add( 61, 48, 96, 80 );
		Note* c = t.add( 67, 96, 96, 120 );
		t.add( 72, 192, 96, 60 );

		QCOMPARE( NoteTransform::transpose( { a, c }, 2 ), 2 );
		QCOMPARE( dump( keysOf( t.vector() ) ), QString( "62,61,69,72" ) );

		QCOMPARE( NoteTransform::transpose( t.vector(), -12 ), 4 );
		QCOMPARE( dump( keysOf( t.vector() ) ), QString( "50,49,57,60" ) );

		QCOMPARE( NoteTransform::transpose( t.vector(), 0 ), 0 );
		QCOMPARE( dump( keysOf( t.vector() ) ), QString( "50,49,57,60" ) );

		// the rails clamp, and a note that cannot move is not counted
		Note* low = t.add( 0, 288, 96, 100 );
		Note* high = t.add( 127, 336, 96, 100 );
		QCOMPARE( NoteTransform::transpose( { low }, -5 ), 0 );
		QCOMPARE( low->key(), 0 );
		QCOMPARE( NoteTransform::transpose( { high }, 5 ), 0 );
		QCOMPARE( high->key(), 127 );

		QCOMPARE( NoteTransform::transpose( { low, high }, 1 ), 1 );
		QCOMPARE( dump( std::vector<int>{ low->key(), high->key() } ), QString( "1,127" ) );

		QCOMPARE( NoteTransform::transpose( { b }, -1000 ), 1 );
		QCOMPARE( b->key(), 0 );
	}

	void velocityTransforms()
	{
		NoteTable t;
		Note* a = t.add( 60, 0, 96, 100 );
		Note* b = t.add( 61, 48, 96, 80 );
		Note* c = t.add( 67, 96, 96, 120 );
		t.add( 72, 192, 96, 60 );

		QCOMPARE( NoteTransform::offsetVelocity( { b, c }, -100 ), 2 );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "100,0,20,60" ) );

		QCOMPARE( NoteTransform::offsetVelocity( t.vector(), 50 ), 4 );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "150,50,70,110" ) );

		// everything clamps at the rail
		QCOMPARE( NoteTransform::offsetVelocity( t.vector(), 500 ), 4 );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "200,200,200,200" ) );

		// and at the rail there is nothing more to gain, so nothing changes
		QCOMPARE( NoteTransform::offsetVelocity( t.vector(), 1 ), 0 );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "200,200,200,200" ) );

		QCOMPARE( NoteTransform::scaleVelocity( t.vector(), 0.5f ), 4 );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "100,100,100,100" ) );

		// factor 1 is exactly a no-op
		QCOMPARE( NoteTransform::scaleVelocity( t.vector(), 1.0f ), 0 );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "100,100,100,100" ) );

		// scaling rounds to the nearest integer
		QCOMPARE( NoteTransform::scaleVelocity( { a }, 0.83f ), 1 );
		QCOMPARE( static_cast<int>( a->getVolume() ), 83 );	// 100 * 0.83 = 83

		// and clamps at the rail
		QCOMPARE( NoteTransform::scaleVelocity( { a }, 10.f ), 1 );
		QCOMPARE( static_cast<int>( a->getVolume() ), 200 );

		// a factor that is not a number has no velocity to scale BY, so it moves
		// nothing at all rather than rounding an undefined product into the rail
		QCOMPARE( NoteTransform::scaleVelocity( { a }, std::numeric_limits<float>::quiet_NaN() ), 0 );
		QCOMPARE( static_cast<int>( a->getVolume() ), 200 );
		QCOMPARE( NoteTransform::scaleVelocity( { a }, std::numeric_limits<float>::infinity() ), 0 );
		QCOMPARE( static_cast<int>( a->getVolume() ), 200 );
		QCOMPARE( NoteTransform::scaleVelocity( { a }, -std::numeric_limits<float>::infinity() ), 0 );
		QCOMPARE( static_cast<int>( a->getVolume() ), 200 );

		// a factor that rounds back to the same value counts as unchanged
		QCOMPARE( NoteTransform::scaleVelocity( { a }, 1.0001f ), 0 );
		QCOMPARE( static_cast<int>( a->getVolume() ), 200 );
	}

	void quantizeToGrid()
	{
		NoteTable t;
		Note* a = t.add( 60, 20, 96, 100 );
		Note* b = t.add( 61, 70, 96, 80 );
		Note* c = t.add( 67, 100, 96, 120 );

		QCOMPARE( NoteTransform::quantizePositions( t.vector(), 48, NoteTransform::QuantizeMode::Nearest ), 3 );
		QCOMPARE( dump( positionsOf( t.vector() ) ), QString( "0,48,96" ) );

		// already on the grid: nothing moves
		QCOMPARE( NoteTransform::quantizePositions( t.vector(), 48, NoteTransform::QuantizeMode::Nearest ), 0 );
		QCOMPARE( dump( positionsOf( t.vector() ) ), QString( "0,48,96" ) );

		a->setPos( TimePos( 20 ) );
		b->setPos( TimePos( 70 ) );
		c->setPos( TimePos( 100 ) );
		QCOMPARE( NoteTransform::quantizePositions( t.vector(), 48, NoteTransform::QuantizeMode::Floor ), 3 );
		QCOMPARE( dump( positionsOf( t.vector() ) ), QString( "0,48,96" ) );

		a->setPos( TimePos( 20 ) );
		b->setPos( TimePos( 70 ) );
		c->setPos( TimePos( 100 ) );
		QCOMPARE( NoteTransform::quantizePositions( t.vector(), 48, NoteTransform::QuantizeMode::Ceil ), 3 );
		QCOMPARE( dump( positionsOf( t.vector() ) ), QString( "48,96,144" ) );

		// a position exactly on the grid is not moved by Ceil either
		QCOMPARE( NoteTransform::quantizePositions( { b }, 48, NoteTransform::QuantizeMode::Ceil ), 0 );
		QCOMPARE( b->pos(), 96 );

		// a non-positive grid is a no-op
		QCOMPARE( NoteTransform::quantizePositions( t.vector(), 0, NoteTransform::QuantizeMode::Nearest ), 0 );
		QCOMPARE( NoteTransform::quantizePositions( t.vector(), -8, NoteTransform::QuantizeMode::Nearest ), 0 );
		QCOMPARE( dump( positionsOf( t.vector() ) ), QString( "48,96,144" ) );
	}

	void nonPositiveNoteQuantizeGridIsANoop()
	{
		QCOMPARE( Note::quantized( TimePos( 123 ), 0 ).getTicks(), 123 );
		QCOMPARE( Note::quantized( TimePos( 123 ), -8 ).getTicks(), 123 );

		Note note( TimePos( 48 ), TimePos( 123 ), 60 );
		note.quantizePos( 0 );
		note.quantizeLength( 0 );
		QCOMPARE( note.pos().getTicks(), 123 );
		QCOMPARE( note.length().getTicks(), 48 );

		Note empty( TimePos( 0 ), TimePos( 123 ), 60 );
		empty.quantizeLength( -8 );
		QCOMPARE( empty.length().getTicks(), 0 );
	}

	//! BUG new-p12-153: quantising through the Note methods themselves
	//! (Note::quantizePos / quantizeLength, the paths PianoRoll::quantizeNotes
	//! and live-recording auto-quantise take) must keep the pre-quantise
	//! timing, or note.restore_timing can never put it back. The
	//! NoteTransform paths remember first; the Note methods did not.
	void quantizeThroughNoteMethodsKeepsTimingToRestore()
	{
		Note note( TimePos( 29 ), TimePos( 5 ), 60 );
		note.quantizePos( 24 );
		note.quantizeLength( 24 );
		QCOMPARE( note.pos().getTicks(), 0 );
		QCOMPARE( note.length().getTicks(), 24 );
		QVERIFY( note.hasUnquantisedTiming() );
		QVERIFY( note.restoreTiming() );
		QCOMPARE( note.pos().getTicks(), 5 );
		QCOMPARE( note.length().getTicks(), 29 );

		// the zero-length fallback (a length that quantises to 0 becomes one
		// grid) is a real move too, so it keeps the original pair as well
		Note empty( TimePos( 0 ), TimePos( 5 ), 60 );
		empty.quantizeLength( 24 );
		QCOMPARE( empty.length().getTicks(), 24 );
		QVERIFY( empty.hasUnquantisedTiming() );
		QVERIFY( empty.restoreTiming() );
		QCOMPARE( empty.pos().getTicks(), 5 );
		QCOMPARE( empty.length().getTicks(), 0 );
	}

	//! A quantise that moves nothing must not mark the note quantised: no
	//! kept timing, no qpos/qlen on save, restoreTiming() still false.
	void quantizeThroughNoteMethodsKeepsTimingOnlyWhenItMoves()
	{
		Note onGrid( TimePos( 48 ), TimePos( 48 ), 60 );
		onGrid.quantizePos( 24 );
		onGrid.quantizeLength( 24 );
		QCOMPARE( onGrid.pos().getTicks(), 48 );
		QCOMPARE( onGrid.length().getTicks(), 48 );
		QVERIFY( !onGrid.hasUnquantisedTiming() );
		QVERIFY( !onGrid.restoreTiming() );

		Note odd( TimePos( 48 ), TimePos( 16777217 ), 60 );
		odd.quantizePos( 1 );
		QVERIFY( !odd.hasUnquantisedTiming() );
		QVERIFY( !odd.restoreTiming() );
		QCOMPARE( odd.pos().getTicks(), 16777217 );

		Note untouched( TimePos( 29 ), TimePos( 5 ), 60 );
		untouched.quantizePos( 0 );
		untouched.quantizeLength( -8 );
		QVERIFY( !untouched.hasUnquantisedTiming() );
		QVERIFY( !untouched.restoreTiming() );
	}

	//! The first quantise wins: a second quantise through the Note methods
	//! must not overwrite the pair the first one kept.
	void quantizeThroughNoteMethodsKeepsTheFirstTiming()
	{
		Note note( TimePos( 29 ), TimePos( 5 ), 60 );
		note.quantizePos( 24 );
		QCOMPARE( note.pos().getTicks(), 0 );
		note.quantizeLength( 48 );
		QCOMPARE( note.length().getTicks(), 48 );
		QVERIFY( note.restoreTiming() );
		QCOMPARE( note.pos().getTicks(), 5 );
		QCOMPARE( note.length().getTicks(), 29 );
	}

	//! BUG new-p9-487: TimePos::quantize() divided by the snap interval without
	//! a check, so a zero bar count (or one that truncates to zero ticks)
	//! divided by zero. A grid below one tick snaps nothing, so the input comes
	//! back unchanged, the same no-op Note::quantized() gives a non-positive grid.
	void subTickTimePosGridIsANoop()
	{
		QCOMPARE( TimePos( 123 ).quantize( 0.f ).getTicks(), 123 );
		QCOMPARE( TimePos( 123 ).quantize( 0.f, true ).getTicks(), 123 );
		QCOMPARE( TimePos( 123 ).quantize( -1.f ).getTicks(), 123 );
		// 192 ticks per bar * 0.001 bar is 0.192 ticks, which truncates to zero.
		QCOMPARE( TimePos( 123 ).quantize( 0.001f ).getTicks(), 123 );
		// A one-tick grid snaps every whole tick to itself.
		QCOMPARE( TimePos( 123 ).quantize( 1.f / DefaultTicksPerBar ).getTicks(), 123 );
		// A real grid still snaps: 123 on a 12-tick grid rounds down to 120.
		QCOMPARE( TimePos( 123 ).quantize( 1.f / 16 ).getTicks(), 120 );
	}

	//! BUG new-p16-141: a float cannot represent every tick above 2^24, so a
	//! grid of 1 used to move 16,777,217 down to 16,777,216, and near the
	//! tick_t limit the float-to-int conversion left the type's range.
	void quantizeKeepsTickPrecisionPastTheFloatMantissa()
	{
		const tick_t aboveMantissa = 16777217; // 2^24 + 1
		QCOMPARE( Note::quantized( TimePos( aboveMantissa ), 1 ).getTicks(), aboveMantissa );
		QCOMPARE( Note::quantized( TimePos( aboveMantissa ), 2 ).getTicks(), 16777218 );

		// The same value through the note's own quantise path.
		Note note( TimePos( 48 ), TimePos( aboveMantissa ), 60 );
		note.quantizePos( 1 );
		QCOMPARE( note.pos().getTicks(), aboveMantissa );

		// A round-up that leaves tick_t saturates instead of converting an
		// out-of-range float back to int.
		const tick_t maximum = std::numeric_limits<tick_t>::max();
		QCOMPARE( Note::quantized( TimePos( maximum ), 1 ).getTicks(), maximum );
		QCOMPARE( Note::quantized( TimePos( maximum ), 2 ).getTicks(), maximum );
	}

	//! BUG new-p16-245: TimePos( bar, ticks ) computed bar * ticksPerBar + ticks
	//! in the signed tick type with no check, so a large bar was signed overflow -
	//! undefined, and it stored a wrapped position nobody asked for. A bar and
	//! tick pair outside tick_t has no exact position, so it now takes the nearest
	//! one the tick type holds, at the edge of the range: every pair that fits
	//! keeps exactly the position it always had.
	void barPositionOutsideTheTickRangeIsClamped()
	{
		const tick_t ticksPerBar = TimePos::ticksPerBar();
		QVERIFY( ticksPerBar > 0 );

		// The ordinary path is unchanged: bar * ticksPerBar + ticks.
		QCOMPARE( TimePos( 0, 0 ).getTicks(), 0 );
		QCOMPARE( TimePos( 1, 5 ).getTicks(), ticksPerBar + 5 );
		QCOMPARE( TimePos( 4, 24 ).getTicks(), 4 * ticksPerBar + 24 );
		QCOMPARE( TimePos( -1, 0 ).getTicks(), -ticksPerBar );

		const tick_t highest = std::numeric_limits<tick_t>::max();
		const tick_t lowest = std::numeric_limits<tick_t>::min();
		// The bars whose whole length still fits, and the tick offset that takes
		// each of them to the end of the tick range.
		const bar_t highestBar = highest / ticksPerBar;
		const bar_t lowestBar = lowest / ticksPerBar;
		const tick_t highestTicks = static_cast<tick_t>( highest - static_cast<std::int64_t>( highestBar ) * ticksPerBar );
		const tick_t lowestTicks = static_cast<tick_t>( lowest - static_cast<std::int64_t>( lowestBar ) * ticksPerBar );

		// The last positions that fit are exactly the requested ones.
		QCOMPARE( TimePos( highestBar, highestTicks ).getTicks(), highest );
		QCOMPARE( TimePos( lowestBar, lowestTicks ).getTicks(), lowest );

		// One tick past either end no longer fits the tick type: the product and
		// the sum used to wrap around, so the position is clamped instead.
		QCOMPARE( TimePos( highestBar, static_cast<tick_t>( highestTicks + 1 ) ).getTicks(), highest );
		QCOMPARE( TimePos( static_cast<bar_t>( highestBar + 1 ), 0 ).getTicks(), highest );
		QCOMPARE( TimePos( lowestBar, static_cast<tick_t>( lowestTicks - 1 ) ).getTicks(), lowest );
		QCOMPARE( TimePos( static_cast<bar_t>( lowestBar - 1 ), 0 ).getTicks(), lowest );
		QCOMPARE( TimePos( std::numeric_limits<bar_t>::max(), 0 ).getTicks(), highest );
		QCOMPARE( TimePos( std::numeric_limits<bar_t>::min(), 0 ).getTicks(), lowest );
	}

	//! quantizeNotes() - the options form the groove menu and groove.quantize use - by every mode,
	//! and its velocity humanise: bounded, clamped, reproducible from the seed (gate 2, hosted run
	//! 36747963198: the Floor/Ceil targets and the velocity draw entered uncovered).
	void quantizeNotesByModeAndHumaniseVelocity()
	{
		const auto positionsAfter = []( NoteTransform::QuantizeMode mode ) {
			NoteTable t;
			t.add( 60, 50, 24, 100 );
			t.add( 62, 70, 24, 100 );
			t.add( 64, 96, 24, 100 );
			NoteTransform::QuantizeOptions options;
			options.grid = 48;
			options.mode = mode;
			NoteTransform::quantizeNotes( t.vector(), options );
			return dump( positionsOf( t.vector() ) );
		};
		QCOMPARE( positionsAfter( NoteTransform::QuantizeMode::Nearest ), QString( "48,48,96" ) );
		QCOMPARE( positionsAfter( NoteTransform::QuantizeMode::Floor ), QString( "48,48,96" ) );
		QCOMPARE( positionsAfter( NoteTransform::QuantizeMode::Ceil ), QString( "96,96,96" ) );

		const auto velocitiesAfter = []( uint32_t seed ) {
			NoteTable t;
			for( int i = 0; i < 16; ++i ) { t.add( 48 + i, i * 48, 24, i % 2 ? 195 : 5 ); }
			NoteTransform::QuantizeOptions options;
			options.grid = 48;
			options.humaniseVelocity = 20;
			options.seed = seed;
			NoteTransform::quantizeNotes( t.vector(), options );
			return volumesOf( t.vector() );
		};
		const std::vector<int> first = velocitiesAfter( 7 );
		QCOMPARE( velocitiesAfter( 7 ), first );
		QVERIFY( velocitiesAfter( 8 ) != first );
		bool anyMoved = false;
		for( std::size_t i = 0; i < first.size(); ++i )
		{
			const int start = i % 2 ? 195 : 5;
			QVERIFY( first[i] >= static_cast<int>( MinVolume ) && first[i] <= static_cast<int>( MaxVolume ) );
			QVERIFY( std::abs( first[i] - start ) <= 20 );
			anyMoved = anyMoved || first[i] != start;
		}
		QVERIFY( anyMoved );
	}

	//! BUG new-p16-147: the humanise jitter was added to the quantised position
	//! in an int, so a note near tick_t's ceiling plus a positive draw overflowed
	//! the addition - undefined behaviour, and in practice a wrap to a large
	//! negative that the floor at 0 turned into tick 0: the note jumped to the
	//! start of the song instead of staying on its slot. The sum is 64-bit now
	//! and saturates at the last tick the type can hold, the bound Note::quantized
	//! already applies (src/core/Note.cpp).
	void humaniseOnACeilingNoteStaysWithinItsBound()
	{
		const tick_t maximum = std::numeric_limits<tick_t>::max();
		// The widest jitter the control surface allows: humanise_ticks is capped
		// at (grid - 1) / 2, so a seven-tick grid takes a three-tick draw. The
		// Floor target is two ticks short of the ceiling, so a +2 or +3 draw
		// crosses it - the smallest surface-reachable case that does.
		const tick_t grid = 7;
		const tick_t span = 3;
		// Floor takes the note to (maximum / grid) * grid.
		const tick_t target = ( maximum / grid ) * grid;
		bool saturates = false;
		for( uint32_t seed = 0; seed < 64; ++seed )
		{
			const tick_t moved = humanisedPosition( maximum, grid,
				NoteTransform::QuantizeMode::Floor, span, seed );
			QVERIFY2( insideHumaniseBound( moved, target, span ),
				qPrintable( QStringLiteral( "seed %1 left the note at %2, outside [%3, %4]" )
					.arg( seed ).arg( moved ).arg( target - span ).arg( maximum ) ) );
			saturates = saturates || moved == maximum;
		}
		// And the positive draws did land ON the ceiling: the bound above would
		// hold vacuously if none of these seeds drew one.
		QVERIFY( saturates );
	}

	//! The engine takes the humanise amount as given (the surface's cap is the
	//! one above), so the ceiling bound holds in every mode and for a span wider
	//! than one tick: the note saturates at the last tick, it never wraps.
	void humaniseSaturatesAtTheCeilingInEveryMode()
	{
		const tick_t maximum = std::numeric_limits<tick_t>::max();
		const tick_t span = 8;
		const NoteTransform::QuantizeMode modes[] = { NoteTransform::QuantizeMode::Nearest,
			NoteTransform::QuantizeMode::Floor, NoteTransform::QuantizeMode::Ceil };
		for( NoteTransform::QuantizeMode mode : modes )
		{
			// A one-tick grid leaves the note exactly where it is in every mode,
			// so the humanise is the only thing that moves it.
			bool saturates = false;
			for( uint32_t seed = 0; seed < 64; ++seed )
			{
				const tick_t moved = humanisedPosition( maximum, 1, mode, span, seed );
				QVERIFY( insideHumaniseBound( moved, maximum, span ) );
				saturates = saturates || moved == maximum;
			}
			QVERIFY( saturates );
		}
	}

	void snapToScaleMovesOnlyOutOfKeyNotes()
	{
		NoteTable t;
		Note* cSharp = t.add( 61, 0, 96, 100 );	// C# -> C
		Note* fSharp = t.add( 66, 48, 96, 80 );	// F# -> F
		t.add( 67, 96, 96, 120 );		// G  -> untouched
		Note* aSharp = t.add( 70, 192, 96, 60 );	// A# -> A

		QCOMPARE( NoteTransform::snapToScale( t.vector(), CMajor ), 3 );
		QCOMPARE( dump( keysOf( t.vector() ) ), QString( "60,65,67,69" ) );

		// already in the scale: nothing moves
		QCOMPARE( NoteTransform::snapToScale( t.vector(), CMajor ), 0 );
		QCOMPARE( dump( keysOf( t.vector() ) ), QString( "60,65,67,69" ) );

		// D# sits one below E and one above D, both in C major: the tie
		// resolves downward
		Note* dSharp = t.add( 63, 240, 96, 100 );
		QCOMPARE( NoteTransform::snapToScale( { dSharp }, CMajor ), 1 );
		QCOMPARE( dSharp->key(), 62 );

		// when only the upper neighbour is in the scale, the note moves up:
		// F# is five semitones below B, and nowhere near the C below it
		Note* fLow = t.add( 6, 288, 96, 100 );
		QCOMPARE( NoteTransform::snapToScale( { fLow }, { 0, 11 } ), 1 );
		QCOMPARE( fLow->key(), 11 );

		// an empty scale is a no-op
		QCOMPARE( NoteTransform::snapToScale( { dSharp }, {} ), 0 );
		QCOMPARE( dSharp->key(), 62 );

		// A scale whose only pitch class is 11 is eleven semitones from the
		// bottom key, which is further than the octave the search covers - and
		// yet 11 is a perfectly legal key, so the note must be taken there
		// rather than left out of scale with the boundary note claiming it is.
		Note* lowest = t.add( 0, 384, 96, 100 );
		QCOMPARE( NoteTransform::snapToScale( { lowest }, { 11 } ), 1 );
		QCOMPARE( lowest->key(), 11 );

		// and at the top of the range, the other way round
		Note* highest = t.add( 127, 480, 96, 100 );
		QCOMPARE( NoteTransform::snapToScale( { highest }, { 0 } ), 1 );
		QCOMPARE( highest->key(), 120 );

		// a note that has nowhere to go keeps its key and is not counted
		Note* railed = t.add( 0, 336, 96, 100 );
		QCOMPARE( NoteTransform::snapToScale( { railed }, CMajor ), 0 );
		QCOMPARE( railed->key(), 0 );

		// C# is still out of C major, so the selection has not been "fixed"
		// into a no-op
		QCOMPARE( cSharp->key(), 60 );
		QCOMPARE( fSharp->key(), 65 );
		QCOMPARE( aSharp->key(), 69 );
	}

	void sortByPositionRestoresClipOrder()
	{
		NoteTable t;
		t.add( 60, 96, 96, 100 );
		t.add( 61, 0, 96, 80 );
		t.add( 64, 0, 96, 120 );

		// deliberately shuffled, as a transform can leave it
		NoteVector shuffled = t.vector();
		std::swap( shuffled[0], shuffled[2] );
		NoteTransform::sortByPosition( shuffled );

		// position ascending, then key descending - the order Note::lessThan
		// defines and MidiClip expects
		QCOMPARE( dump( keysOf( shuffled ) ), QString( "64,61,60" ) );
		QCOMPARE( dump( positionsOf( shuffled ) ), QString( "0,0,96" ) );
	}

	void selectThenTransformIsExact()
	{
		NoteTable t;
		t.add( 60, 0, 96, 100 );	// in C
		t.add( 61, 48, 96, 80 );	// out of C
		t.add( 67, 96, 96, 120 );	// in C
		t.add( 72, 192, 96, 60 );	// in C

		// the pipeline a piano-roll command would run: select the out-of-key
		// notes, then snap them in
		NoteTransform::Filter outOfKey;
		outOfKey.scaleMatch = NoteTransform::ScaleMatch::OutOfScale;
		outOfKey.scaleDegrees = CMajor;
		const NoteVector selected = NoteTransform::select( t.vector(), outOfKey );
		QCOMPARE( dump( keysOf( selected ) ), QString( "61" ) );

		QCOMPARE( NoteTransform::snapToScale( selected, CMajor ), 1 );
		QCOMPARE( dump( keysOf( t.vector() ) ), QString( "60,60,67,72" ) );

		// and a second pass finds nothing left out of key
		QCOMPARE( NoteTransform::select( t.vector(), outOfKey ).size(), std::size_t( 0 ) );

		// the same pipeline as "select the loud notes and quieten them"
		NoteTransform::Filter loud;
		loud.useVelocityRange = true;
		loud.minVelocity = 100;
		loud.maxVelocity = 200;
		const NoteVector loudNotes = NoteTransform::select( t.vector(), loud );
		QCOMPARE( dump( volumesOf( loudNotes ) ), QString( "100,120" ) );
		QCOMPARE( NoteTransform::offsetVelocity( loudNotes, -20 ), 2 );
		QCOMPARE( dump( volumesOf( t.vector() ) ), QString( "80,80,100,60" ) );
	}
};

QTEST_GUILESS_MAIN(NoteTransformTest)
#include "NoteTransformTest.moc"
