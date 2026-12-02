/*
 * AudioSampleRecorderTest.cpp - the take's frame total decides the destination, and the copy
 *                             lays the blocks out from it (cluster new-p10-505)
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth
 * Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! THE BUG (cluster new-p14-406): framesRecorded() - the progress query a caller polls while
 *  capture runs - summed m_buffers, the list writeBuffer() appends to on the capture thread. A
 *  poll from any other thread therefore iterated a QList that was being appended to and
 *  reallocated: a wrong count, or a walk through freed storage. It also cost one traversal per
 *  poll. The fix publishes the running total in std::atomic<f_cnt_t> m_framesRecorded and makes
 *  framesRecorded() one load of it.
 *
 *  The slots below pin that contract WITHOUT a thread, a sleep or a wall clock:
 *   - the total after real blocks are appended is the number of frames appended (unchanged
 *     behaviour, on both products);
 *   - a total driven past what f_cnt_t can name reports the maximum instead of wrapping, driven
 *     through the real publish path writeBuffer() runs, not by seeding the block list;
 *   - the published total does not depend on the block list at all: dropping every captured block
 *     leaves the count a caller already read intact, which is the no-thread form of "the query
 *     never touches the container the writer mutates". Pre-fix this slot reads the emptied list
 *     and reports zero.
 *
 *  The source builds against the pre-fix product as well as the fixed one: the pre-fix recorder
 *  has no published count, which the PublishesFrameCount concept below detects, so the saturation
 *  slot FAILS with its own message instead of the suite failing to compile.
 *
 *  THE OTHER BUG (cluster new-p10-505): createSampleBuffer() sized its destination from an unchecked
 *  sum of the captured blocks and then walked it with `auto framesCopied = 0;` - a signed `int`
 *  offset - so a take past INT_MAX frames (about 12.4 hours at 48 kHz) indexed the destination
 *  with an overflowed offset. framesRecorded() added those same counts unchecked.
 *
 *  This test is written against the recorder's OWN members, not against any helper the fix
 *  introduced, so the SAME SOURCE builds and runs on the pre-fix product and on the fixed one:
 *  reverting the product hunks makes two of these slots fail with their own assertions instead
 *  of failing to build.
 *   - the total the destination cannot hold: the pre-fix product throws std::length_error out of
 *     `std::vector<SampleFrame>(frames)` (an uncaught exception inside a DAW's stop path); the
 *     fixed product refuses the take with nullptr before it allocates anything;
 *   - framesRecorded() past what f_cnt_t can name: the pre-fix product wraps to a SMALLER count;
 *     the fixed product saturates;
 *   - the same copy loop at a size a test can afford: two blocks land at the offsets the total
 *     gives them, frame for frame, which is the behaviour the overflow destroys.
 *
 *  The copy-offset overflow itself needs a destination of more than INT_MAX frames - 2^31
 *  SampleFrames of 8 bytes, 17.2 GiB - so no test can execute that copy without allocating it;
 *  what is pinned here is the arithmetic that computes it (the total and the offsets) at every
 *  size a test can hold.
 */

#include <QtTest>

#include <QList>
#include <QPair>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "SampleBuffer.h"
#include "SampleFrame.h"

/* White-box, and deliberately so: the recorder keeps its captured blocks in a private list and
 * the class is abstract (it leaves AudioDevice's two pure virtuals to a backend), so a test that
 * drives the REAL createSampleBuffer() has to open the access specifier. Both the pre-fix and the
 * fixed header declare the same members under `private:`, so this one source compiles against
 * both. The redefinition is undone immediately and every header the recorder needs is included
 * above it, so it reaches nothing but that class body. */
#define private public
#include "AudioSampleRecorder.h"
#undef private

using namespace lmms;

namespace
{

//! A recorder a test can construct: the two pure virtuals AudioSampleRecorder leaves to a
//! backend, and no processing.
class TestRecorder : public AudioSampleRecorder
{
public:
	explicit TestRecorder( AudioEngine* engine ) :
		AudioSampleRecorder( DEFAULT_CHANNELS, s_opened, engine )
	{
	}

	//! A block the recorder never captured - the count it claims is the test's, and the
	//! destructor still frees it with delete[] like every real block.
	void captureClaiming( const f_cnt_t frames )
	{
		m_buffers.push_back( qMakePair( new SampleFrame[1], frames ) );
	}

	//! Free the captured blocks and empty the list, so the published total can be read with no
	//! block standing behind it - the no-thread form of a writer mutating the container under a
	//! reader. Frees every block, so nothing leaks.
	void dropCapturedBlocks()
	{
		for( const auto& block : m_buffers )
		{
			delete[] block.first;
		}
		m_buffers.clear();
	}

private:
	void startProcessingImpl() override {}
	void stopProcessingImpl() override {}

	static bool s_opened;
};

bool TestRecorder::s_opened = false;

/*! The fix publishes the running total in `m_framesRecorded`; the pre-fix recorder has no such
 *  member. A requires-expression asks for it without a hard error, so ONE source builds against
 *  both products and the saturation slot FAILS on the unfixed one instead of the suite not
 *  running at all. The static_assert is the race fix itself stated as a type: the published count
 *  has to be atomic, because the capture thread writes it while other threads read it. */
template <typename Recorder>
concept PublishesFrameCount = requires( Recorder& recorder ) { recorder.m_framesRecorded; };

template <PublishesFrameCount Recorder>
constexpr bool publishesAnAtomicCount()
{
	return std::is_same_v<std::remove_cvref_t<decltype( std::declval<Recorder&>().m_framesRecorded )>,
		std::atomic<f_cnt_t>>;
}

//! Start the published total at \a frames. False when the recorder publishes no count at all.
template <typename Recorder>
bool preSetPublishedCount( Recorder& recorder, const f_cnt_t frames )
{
	if constexpr( PublishesFrameCount<Recorder> )
	{
		static_assert( publishesAnAtomicCount<Recorder>(),
			"the published frame count must be a std::atomic: the capture thread stores it while "
			"framesRecorded() reads it from any thread" );
		recorder.m_framesRecorded.store( frames );
		return true;
	}
	return false;
}

} // namespace


class AudioSampleRecorderTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init( true );
		QVERIFY( Engine::audioEngine() != nullptr );
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void aTotalTheDestinationCannotHoldIsRefusedWithoutThrowing();
	void theTotalFollowsTheBlocksThatAreAppended();
	void framesRecordedSaturatesInsteadOfWrapping();
	void thePublishedTotalDoesNotWalkTheBlockList();
	void aTakeThatFitsIsCopiedAtTheRightOffsets();
};


//! The normal path: an empty take reports nothing, and every appended block moves the total by
//! exactly its own frame count. Passes on the pre-fix product too - it is the behaviour the fix
//! must not change - and pins the count the other two progress slots start from.
void AudioSampleRecorderTest::theTotalFollowsTheBlocksThatAreAppended()
{
	TestRecorder recorder( Engine::audioEngine() );
	QCOMPARE( recorder.framesRecorded(), f_cnt_t( 0 ) );

	SampleFrame first[2] = { SampleFrame( 1.0f, -1.0f ), SampleFrame( 1.5f, -1.5f ) };
	SampleFrame second[3] = { SampleFrame( 2.0f, -2.0f ), SampleFrame( 2.5f, -2.5f ),
		SampleFrame( 3.0f, -3.0f ) };
	recorder.writeBuffer( first, 2 );
	QCOMPARE( recorder.framesRecorded(), f_cnt_t( 2 ) );
	recorder.writeBuffer( second, 3 );
	QCOMPARE( recorder.framesRecorded(), f_cnt_t( 5 ) );
	// A second read is the same read: the query is a published value, not a fresh walk.
	QCOMPARE( recorder.framesRecorded(), f_cnt_t( 5 ) );
}


//! The exhaustion path: a total driven past what f_cnt_t can name is reported as the largest
//! nameable count, never wrapped to a small one - driven through the publish path writeBuffer()
//! runs, with real blocks. Pre-fix: there is no published count to drive, so the slot fails with
//! its own message; with a non-saturating publish the last frame wraps the total to zero.
void AudioSampleRecorderTest::framesRecordedSaturatesInsteadOfWrapping()
{
	const f_cnt_t largest = std::numeric_limits<f_cnt_t>::max();
	TestRecorder recorder( Engine::audioEngine() );

	QVERIFY2( preSetPublishedCount( recorder, largest - 2 ),
		"the recorder publishes no frame count: framesRecorded() would have to walk the block list" );
	QCOMPARE( recorder.framesRecorded(), largest - 2 );

	// Two real frames reach the largest nameable count exactly...
	SampleFrame two[2] = { SampleFrame( 0.25f, -0.25f ), SampleFrame( 0.5f, -0.5f ) };
	recorder.writeBuffer( two, 2 );
	QCOMPARE( recorder.framesRecorded(), largest );

	// ...and one more frame must saturate there instead of wrapping the total to zero.
	SampleFrame one[1] = { SampleFrame( 0.75f, -0.75f ) };
	recorder.writeBuffer( one, 1 );
	QCOMPARE( recorder.framesRecorded(), largest );
}


//! The no-thread form of the race the finding reports: the query must not be derived from the
//! container the capture thread mutates. Dropping every captured block leaves the total a caller
//! already read unchanged. Pre-fix: framesRecorded() sums the now-empty list and reports zero.
void AudioSampleRecorderTest::thePublishedTotalDoesNotWalkTheBlockList()
{
	TestRecorder recorder( Engine::audioEngine() );

	SampleFrame first[3] = { SampleFrame( 1.0f, -1.0f ), SampleFrame( 1.5f, -1.5f ),
		SampleFrame( 2.0f, -2.0f ) };
	SampleFrame second[2] = { SampleFrame( 2.5f, -2.5f ), SampleFrame( 3.0f, -3.0f ) };
	recorder.writeBuffer( first, 3 );
	recorder.writeBuffer( second, 2 );
	QCOMPARE( recorder.framesRecorded(), f_cnt_t( 5 ) );

	recorder.dropCapturedBlocks();
	QCOMPARE( recorder.framesRecorded(), f_cnt_t( 5 ) );
}


//! A take whose total no destination vector can hold: no throw, no allocation, nullptr.
//! Pre-fix: std::vector<SampleFrame>(frames) throws std::length_error out of this call.
void AudioSampleRecorderTest::aTotalTheDestinationCannotHoldIsRefusedWithoutThrowing()
{
	TestRecorder recorder( Engine::audioEngine() );
	recorder.captureClaiming( std::numeric_limits<f_cnt_t>::max() );

	std::shared_ptr<const SampleBuffer> take;
	try
	{
		take = recorder.createSampleBuffer();
	}
	catch( const std::exception& error )
	{
		QFAIL( qPrintable( QStringLiteral( "createSampleBuffer() threw: %1" )
			.arg( QString::fromUtf8( error.what() ) ) ) );
	}

	QVERIFY2( take == nullptr, "a total the destination cannot hold must be refused, not attempted" );
}


//! The copy at a size a test can hold: the second block starts exactly one destination offset
//! past the first, and no frame is dropped, duplicated or reordered.
void AudioSampleRecorderTest::aTakeThatFitsIsCopiedAtTheRightOffsets()
{
	TestRecorder recorder( Engine::audioEngine() );

	// Block 1: two frames, left = 1.0, 1.5. Block 2: three frames, left = 2.0, 2.5, 3.0.
	SampleFrame first[2] = { SampleFrame( 1.0f, -1.0f ), SampleFrame( 1.5f, -1.5f ) };
	SampleFrame second[3] = { SampleFrame( 2.0f, -2.0f ), SampleFrame( 2.5f, -2.5f ),
		SampleFrame( 3.0f, -3.0f ) };
	recorder.writeBuffer( first, 2 );
	recorder.writeBuffer( second, 3 );
	QCOMPARE( recorder.framesRecorded(), f_cnt_t( 5 ) );

	const std::shared_ptr<const SampleBuffer> take = recorder.createSampleBuffer();
	QVERIFY( take != nullptr );
	QCOMPARE( take->size(), std::size_t( 5 ) );

	const SampleFrame* frames = take->data();
	QCOMPARE( frames[0].left(), 1.0f );
	QCOMPARE( frames[1].left(), 1.5f );
	// Offset 2 - where the int copy cursor placed block 2.
	QCOMPARE( frames[2].left(), 2.0f );
	QCOMPARE( frames[3].left(), 2.5f );
	QCOMPARE( frames[4].left(), 3.0f );
	QCOMPARE( frames[4].right(), -3.0f );
}


QTEST_GUILESS_MAIN(AudioSampleRecorderTest)
#include "AudioSampleRecorderTest.moc"
