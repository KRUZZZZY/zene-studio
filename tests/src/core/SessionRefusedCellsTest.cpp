/*
 * SessionRefusedCellsTest.cpp - which cells the audio thread refused to install
 * (cluster 3537).
 *
 * The fixed content table holds SessionSlotContentTable::Capacity entries. A
 * cell published past that is refused on the audio thread: droppedCommands()
 * counts it (aRefusedContentInstallIsCountedAsDropped, SessionPlaybackTest),
 * and refusedContentCells() NAMES it, so a caller can tell which cells were
 * queued but never published. Own file because SessionPlaybackTest.cpp is
 * close to the 500-code-line file-length limit.
 *
 * Deterministic: the clock is injected and processAudio() is the synchronous
 * drain seam; no sleeps, threads or wall-clock time.
 */
#include <QSet>
#include <QtTest/QtTest>

#include <cstdint>

#include "SessionPlayback.h"
#include "SessionScheduler.h"

using namespace lmms;

namespace
{

constexpr f_cnt_t kFramesPerPeriod = 16;

SessionClockContext clock0()
{
	SessionClockContext ctx;
	ctx.positionTicks = 0;
	ctx.ticksPerBar = 192;
	ctx.framesPerTick = 4.0f;
	ctx.transportRunning = true;
	return ctx;
}

//! Publishes one cell and lets the audio thread apply it (a refusal included).
bool publishApplied( SessionScheduler& scheduler, int track, int scene, int patternId )
{
	if( !scheduler.publishSlotContent( track, scene, patternId, 0 ) )
	{
		return false;
	}
	scheduler.processAudio( clock0(), kFramesPerPeriod );
	return true;
}

//! Takes every entry of the fixed content table with cells (0..capacity-1, scene).
bool fillContentTable( SessionScheduler& scheduler, int scene )
{
	for( int track = 0; track < int( SessionSlotContentTable::Capacity ); ++track )
	{
		if( !publishApplied( scheduler, track, scene, 4 ) )
		{
			return false;
		}
	}
	return true;
}

} // namespace


class SessionRefusedCellsTest : public QObject
{
	Q_OBJECT

private slots:
	//! Nothing is refused while the table has room.
	void noRefusalListsNothing()
	{
		SessionScheduler scheduler;
		QVERIFY( fillContentTable( scheduler, 0 ) );
		QVERIFY( scheduler.refusedContentCells().isEmpty() );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 0 ) );
	}

	//! Two refused cells are both named, with their pattern, in slot order.
	void refusedCellsAreNamedByTrackSceneAndPattern()
	{
		SessionScheduler scheduler;
		QVERIFY( fillContentTable( scheduler, 0 ) );
		QVERIFY( publishApplied( scheduler, 128, 0, 4 ) );
		QVERIFY( publishApplied( scheduler, 129, 2, 6 ) );

		const QList<SessionScheduler::RefusedContentCell> refused = scheduler.refusedContentCells();
		QCOMPARE( refused.size(), 2 );
		QCOMPARE( refused[0].track, 128 );
		QCOMPARE( refused[0].scene, 0 );
		QCOMPARE( refused[0].patternId, 4 );
		QCOMPARE( refused[1].track, 129 );
		QCOMPARE( refused[1].scene, 2 );
		QCOMPARE( refused[1].patternId, 6 );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 2 ) );
	}

	//! Cell (0,0) is a real cell: the list must name it, not read it as empty.
	void refusedCellAtTheOriginIsIdentifiable()
	{
		SessionScheduler scheduler;
		QVERIFY( fillContentTable( scheduler, 1 ) );
		QVERIFY( publishApplied( scheduler, 0, 0, 5 ) );

		const QList<SessionScheduler::RefusedContentCell> refused = scheduler.refusedContentCells();
		QCOMPARE( refused.size(), 1 );
		QCOMPARE( refused[0].track, 0 );
		QCOMPARE( refused[0].scene, 0 );
		QCOMPARE( refused[0].patternId, 5 );
	}

	//! A cell refused again is listed once, with its newest pattern.
	void refusedCellRefusedTwiceIsListedOnceWithNewestPattern()
	{
		SessionScheduler scheduler;
		QVERIFY( fillContentTable( scheduler, 0 ) );
		QVERIFY( publishApplied( scheduler, 130, 3, 4 ) );
		QVERIFY( publishApplied( scheduler, 130, 3, 8 ) );

		const QList<SessionScheduler::RefusedContentCell> refused = scheduler.refusedContentCells();
		QCOMPARE( refused.size(), 1 );
		QCOMPARE( refused[0].track, 130 );
		QCOMPARE( refused[0].scene, 3 );
		QCOMPARE( refused[0].patternId, 8 );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 2 ) );
	}

	//! A cell that installs once an entry is freed is no longer listed; an
	//! empty publish and a replacement while full are never refusals.
	void aCellThatInstallsLeavesTheList()
	{
		SessionScheduler scheduler;
		QVERIFY( fillContentTable( scheduler, 0 ) );
		QVERIFY( publishApplied( scheduler, 128, 0, 4 ) );
		QVERIFY( publishApplied( scheduler, 129, 2, 6 ) );
		QVERIFY( publishApplied( scheduler, 5, 0, 9 ) ); // replacement
		QVERIFY( publishApplied( scheduler, 200, 0, -1 ) ); // empty
		QCOMPARE( scheduler.refusedContentCells().size(), 2 );

		QVERIFY( publishApplied( scheduler, 5, 0, -1 ) ); // frees an entry
		QVERIFY( publishApplied( scheduler, 128, 0, 4 ) ); // now installs

		const QList<SessionScheduler::RefusedContentCell> refused = scheduler.refusedContentCells();
		QCOMPARE( refused.size(), 1 );
		QCOMPARE( refused[0].track, 129 );
		QCOMPARE( refused[0].scene, 2 );
		QCOMPARE( refused[0].patternId, 6 );
	}

	//! Past MaxRefusedContentCells the stalest refusals are evicted: the newest
	//! cells stay listed, and the count still says how many were refused.
	void refusedCellsPastTheSlotsKeepTheNewest()
	{
		SessionScheduler scheduler;
		constexpr int refusals = int( SessionScheduler::MaxRefusedContentCells ) + 2;
		QVERIFY( fillContentTable( scheduler, 0 ) );
		for( int i = 0; i < refusals; ++i )
		{
			QVERIFY( publishApplied( scheduler, 200 + i, 0, i ) );
		}

		const QList<SessionScheduler::RefusedContentCell> refused = scheduler.refusedContentCells();
		QCOMPARE( refused.size(), int( SessionScheduler::MaxRefusedContentCells ) );
		QSet<int> tracks;
		for( const SessionScheduler::RefusedContentCell& cell : refused )
		{
			tracks.insert( cell.track );
			QCOMPARE( cell.patternId, cell.track - 200 );
		}
		QVERIFY( !tracks.contains( 200 ) );
		QVERIFY( !tracks.contains( 201 ) );
		QVERIFY( tracks.contains( 202 ) );
		QVERIFY( tracks.contains( 200 + refusals - 1 ) );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( refusals ) );
	}

	//! A project change forgets last project's refusals.
	void resetClearsRefusedCells()
	{
		SessionScheduler scheduler;
		QVERIFY( fillContentTable( scheduler, 0 ) );
		QVERIFY( publishApplied( scheduler, 140, 2, 6 ) );
		QCOMPARE( scheduler.refusedContentCells().size(), 1 );

		scheduler.reset();
		scheduler.processAudio( clock0(), kFramesPerPeriod );
		QVERIFY( scheduler.refusedContentCells().isEmpty() );
	}
};

QTEST_GUILESS_MAIN( SessionRefusedCellsTest )
#include "SessionRefusedCellsTest.moc"
