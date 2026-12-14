/*
 * SessionPlaybackTest.cpp - the published content of session cells, and the view
 * the render path reads (board card #597).
 *
 * WHY THIS IS ITS OWN FILE and not two more cases in SessionSchedulerTest.cpp:
 * that file is grandfathered at 549 lines in the whole-tree file-length ratchet,
 * so any addition to it is a regression. A NEW test source is free (it is well
 * under the 500-line limit) and tests/CMakeLists.txt is outside the ratchet's
 * scope, so the feature gets its proof without moving a ratchet.
 *
 * What is proved here is the HAND-OFF, which is the half that was missing: the
 * launch engine already knew that a cell plays and since when, and nothing knew
 * what it holds. So:
 *   - content published on the model thread arrives on the audio thread on the
 *     same queue the launch does, and is what playbackForColumn() reports; (0.5.0) a cell starts at its
 *     loop start, a legato relaunch goes on, and a jump moves a playing cell;
 *   - the reported position is the session clock minus the launch, so it
 *     advances as the clock does;
 *   - a column with nothing launched is never reported as playing;
 *   - a cell that holds NOTHING still takes its column over, with patternId < 0,
 *     which is what keeps "the launch fired" separable from "there was content
 *     to play";
 *   - a project change (reset) drops the published content with the launch
 *     state, so a cell cannot render the PREVIOUS project's pattern.
 */
#include <QtTest/QtTest>

#include <limits>

#include "SessionModel.h"
#include "SessionPlayback.h"
#include "SessionScheduler.h"

using namespace lmms;

namespace
{

constexpr tick_t kTicksPerBar = 192;
constexpr f_cnt_t kFramesPerPeriod = 16;
constexpr float kFramesPerTick = 4.0f;

SessionClockContext clock( tick_t ticks )
{
	SessionClockContext ctx;
	ctx.positionTicks = ticks;
	ctx.ticksPerBar = kTicksPerBar;
	ctx.framesPerTick = kFramesPerTick;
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
	scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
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


class SessionPlaybackTest : public QObject
{
	Q_OBJECT

private slots:
	//! The content a cell holds crosses to the audio thread and is what the
	//! render path reads.
	void publishedContentReachesTheRenderPath()
	{
		SessionScheduler scheduler;

		// Before anything is launched no column is playing, so nothing renders:
		// the pre-#597 behaviour, in miniature.
		QVERIFY( !scheduler.playbackForColumn( 2 ).playing );

		QVERIFY( scheduler.publishSlotContent( 2, 3, 7, 0 ) );
		QVERIFY( scheduler.requestLaunch( 2, 3, LaunchMode::Trigger,
			LaunchQuantisation::Bar ) );
		QVERIFY2( scheduler.slotPhase( 2, 3 ) == SlotPhase::Idle,
			"the model-thread push reached the audio thread before it ran" );

		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		const SessionSlotPlayback played = scheduler.playbackForColumn( 2 );
		QVERIFY2( played.playing, "the launched column is not reported as playing" );
		QCOMPARE( played.patternId, 7 );
		// The position is the session clock minus the launch it is playing.
		QCOMPARE( int( played.positionTicks ), 0 );
		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 2 ).positionTicks ), 100 );

		// A column with no slot launched is never rendered, whatever a cell
		// elsewhere holds.
		QVERIFY( !scheduler.playbackForColumn( 3 ).playing );
	}

	void aTriggerRetriggerKeepsTakingOverItsColumnUntilTheGridLine()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0 ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger,
			LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.trackIsSessionActive( 0 ) );
		QCOMPARE( scheduler.playbackForColumn( 0 ).patternId, 7 );

		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger,
			LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );

		QCOMPARE( scheduler.slotPhase( 0, 0 ), SlotPhase::LaunchPending );
		QVERIFY2( scheduler.trackIsSessionActive( 0 ),
			"a pending retrigger released arrangement takeover before its grid line" );
		SessionSlotPlayback waiting = scheduler.playbackForColumn( 0 );
		QVERIFY2( waiting.playing, "a pending retrigger stopped rendering the current clip" );
		QCOMPARE( waiting.patternId, 7 );
		QCOMPARE( int( waiting.positionTicks ), 100 );

		scheduler.processAudio( clock( 120 ), kFramesPerPeriod );
		QVERIFY( scheduler.trackIsSessionActive( 0 ) );
		waiting = scheduler.playbackForColumn( 0 );
		QVERIFY( waiting.playing );
		QCOMPARE( waiting.patternId, 7 );
		QCOMPARE( int( waiting.positionTicks ), 120 );
	}

	void aFirstPendingLaunchDoesNotTakeOverItsColumn()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0 ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger,
			LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );

		QCOMPARE( scheduler.slotPhase( 0, 0 ), SlotPhase::LaunchPending );
		QVERIFY( !scheduler.trackIsSessionActive( 0 ) );
		QVERIFY( !scheduler.playbackForColumn( 0 ).playing );
	}

	//! The control: an EMPTY cell takes its column over and holds nothing.
	void anEmptyCellStillTakesItsColumnOverAndHoldsNothing()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger,
			LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		const SessionSlotPlayback silent = scheduler.playbackForColumn( 0 );
		QVERIFY2( silent.playing, "the take-over itself did not happen" );
		QCOMPARE( silent.patternId, -1 );
	}

	//! A clip launched on a column takes it over - the clip that was playing stops - and a
	//! legato cell continues the outgoing clip's phase instead of starting from its top
	//! (engine audit E1).
	void aLegatoLaunchContinuesThePhaseOfTheClipItTakesOver()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0 ) );
		QVERIFY( scheduler.publishSlotContent( 0, 1, 8, 0, true ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.requestLaunch( 0, 1, LaunchMode::Trigger, LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );  // still the first clip
		QCOMPARE( scheduler.playbackForColumn( 0 ).patternId, 7 );
		scheduler.processAudio( clock( kTicksPerBar + 50 ), kFramesPerPeriod );
		const SessionSlotPlayback played = scheduler.playbackForColumn( 0 );
		QCOMPARE( played.patternId, 8 );
		QCOMPARE( int( played.positionTicks ), int( kTicksPerBar + 50 ) );  // not 50: the phase went on
		QCOMPARE( scheduler.slotPhase( 0, 0 ), SlotPhase::Idle );
	}

	void aNonLegatoLaunchStartsFromItsTop()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0 ) );
		QVERIFY( scheduler.publishSlotContent( 0, 1, 8, 0 ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.requestLaunch( 0, 1, LaunchMode::Trigger, LaunchQuantisation::Bar ) );
		// The press is drained by the next period, which quantises it to the bar after THAT period (here: bar 1),
		// as a running engine drains it within a period of the press.
		scheduler.processAudio( clock( 10 ), kFramesPerPeriod );
		scheduler.processAudio( clock( kTicksPerBar + 50 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 0 ).positionTicks ), 50 );
	}

	//! new-p10-388: a cell start near INT_MAX plus the elapsed position must saturate, not wrap
	//! to a negative position that the render path would read.
	void aHugeCellStartSaturatesInsteadOfWrapping()
	{
		SessionScheduler scheduler;
		constexpr tick_t huge = std::numeric_limits<tick_t>::max();
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0, false, huge ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 0 ).positionTicks, huge );

		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 0 ).positionTicks, huge );

		// The ordinary start still just adds.
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0, false, 48 ) );
		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 0 ).positionTicks ), 148 );
	}

	//! Re-publishing a cell replaces its content; it does not take a second
	//! entry (the table installs in place for a cell it already knows).
	void republishingACellReplacesItsContent()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 1, 1, 5, 0 ) );
		QVERIFY( scheduler.publishSlotContent( 1, 1, 9, 0 ) );
		QVERIFY( scheduler.requestLaunch( 1, 1, LaunchMode::Trigger,
			LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		QCOMPARE( scheduler.playbackForColumn( 1 ).patternId, 9 );
	}

	//! A project change must not leave a cell able to render the previous
	//! project's pattern.
	void resetDropsPublishedContentWithTheLaunchState()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0 ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger,
			LaunchQuantisation::Bar ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 0 ).patternId, 7 );

		scheduler.reset();
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		QVERIFY2( !scheduler.playbackForColumn( 0 ).playing,
			"a reset left the column playing" );
	}

	//! Each quantisation value must mean a GRID, not just a name: the round-trip
	//! test (SessionPlaybackRenderTest) proves a name survives the surface, and
	//! this proves the tick quantum that name stands for. The sub-bar values were
	//! added on 2026-09-28, and a value that round-trips but quantises on the
	//! wrong grid would be worse than not having it.
	void everyQuantisationValueMeansItsGrid()
	{
		const struct { LaunchQuantisation value; tick_t ticks; } grid[] = {
			{LaunchQuantisation::None,      0},
			{LaunchQuantisation::Sixteenth, kTicksPerBar / 16},
			{LaunchQuantisation::Eighth,    kTicksPerBar / 8},
			{LaunchQuantisation::Quarter,   kTicksPerBar / 4},
			{LaunchQuantisation::Half,      kTicksPerBar / 2},
			{LaunchQuantisation::Bar,       kTicksPerBar},
			{LaunchQuantisation::TwoBars,   2 * kTicksPerBar},
			{LaunchQuantisation::FourBars,  4 * kTicksPerBar},
			{LaunchQuantisation::EightBars, 8 * kTicksPerBar},
		};
		for (const auto& g : grid)
		{
			QCOMPARE(quantisationTicks(g.value, kTicksPerBar), g.ticks);
		}

		// And the value must reach the launch decision: from tick 100 the next
		// 1/4-bar line is 144, the next bar line 192, and None takes effect where
		// the clock already is.
		QCOMPARE(int(launchTickAt(LaunchQuantisation::Quarter, clock(100))), 144);
		QCOMPARE(int(launchTickAt(LaunchQuantisation::Bar, clock(100))), 192);
		QCOMPARE(int(launchTickAt(LaunchQuantisation::None, clock(100))), 100);
		// A position already ON a line takes effect at that line.
		QCOMPARE(int(launchTickAt(LaunchQuantisation::Bar, clock(192))), 192);
	}

	//! Drain the command queue while publishing, then prove the 128th distinct
	//! cell is installed and the next one is refused by the content table.
	void aFullTableRefusesAndLeavesTheCellSilent()
	{
		SessionScheduler scheduler;
		constexpr int expectedCapacity = 128;
		QCOMPARE( SessionSlotContentTable::Capacity, std::size_t( expectedCapacity ) );
		for( int i = 0; i < expectedCapacity; ++i )
		{
			QVERIFY( scheduler.publishSlotContent( i, 0, 4, 0 ) );
			if( ( i + 1 ) % 64 == 0 )
			{
				// Install each batch before filling the next one, so rejection
				// cannot come from the 256-command queue.
				scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
			}
		}

		// Queue one more distinct cell after all 128 prior entries have been
		// installed. The enqueue succeeds; the audio-thread table must refuse it.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity, 0, 4, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		QVERIFY( scheduler.requestLaunch( expectedCapacity - 1, 0,
			LaunchMode::Trigger, LaunchQuantisation::None ) );
		QVERIFY( scheduler.requestLaunch( expectedCapacity, 0,
			LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		const SessionSlotPlayback installed = scheduler.playbackForColumn( expectedCapacity - 1 );
		QVERIFY( installed.playing );
		QCOMPARE( installed.patternId, 4 );
		const SessionSlotPlayback refused = scheduler.playbackForColumn( expectedCapacity );
		QVERIFY( refused.playing );
		QCOMPARE( refused.patternId, -1 );
	}

	//! A content install refused by the full fixed table is counted as dropped,
	//! exactly like a Follow plan or a press with no free entry: enqueueing
	//! succeeds (the 256-command queue is not the bound), the refusal happens
	//! when the audio thread installs, and only then is the count visible.
	//! Re-publishing a known cell and publishing an empty one need no new
	//! entry and are not drops; freeing an entry lets the refused cell in.
	void aRefusedContentInstallIsCountedAsDropped()
	{
		SessionScheduler scheduler;
		constexpr int expectedCapacity = int( SessionSlotContentTable::Capacity );
		for( int i = 0; i < expectedCapacity; ++i )
		{
			QVERIFY( scheduler.publishSlotContent( i, 0, 4, 0 ) );
			if( ( i + 1 ) % 64 == 0 )
			{
				scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
			}
		}
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 0 ) );

		// One distinct cell too many: the enqueue succeeds, the install is
		// refused, and the refusal is counted where it happens.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity, 0, 4, 0 ) );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 1 ) );

		// Re-publishing a known cell replaces it in place: no entry needed,
		// no drop, and the new content is what plays.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity - 1, 0, 9, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 1 ) );
		QVERIFY( scheduler.requestLaunch( expectedCapacity - 1, 0,
			LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( expectedCapacity - 1 ).patternId, 9 );

		// An empty unknown cell takes no entry, so a full table does not
		// refuse it either.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity + 72, 0, -1, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 1 ) );

		// Giving an entry back frees the table: the cell refused above now
		// installs, still with no further drop.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity - 1, 0, -1, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.publishSlotContent( expectedCapacity, 0, 4, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.droppedCommands(), std::uint64_t( 1 ) );
		QVERIFY( scheduler.requestLaunch( expectedCapacity, 0,
			LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( expectedCapacity ).patternId, 4 );
	}

	//! The refused cells are IDENTIFIABLE, not just countable: the audio thread
	//! records each cell it could not install (track, scene, pattern), a model
	//! thread caller reads the newest ones back, and a cell that later installs
	//! (after an entry is freed) is no longer reported as refused. Replacement
	//! and empty publishes while full are not refusals and never appear.
	void refusedContentCellsAreIdentifiable()
	{
		SessionScheduler scheduler;
		constexpr int expectedCapacity = int( SessionSlotContentTable::Capacity );
		for( int i = 0; i < expectedCapacity; ++i )
		{
			QVERIFY( scheduler.publishSlotContent( i, 0, 4, 0 ) );
			if( ( i + 1 ) % 64 == 0 )
			{
				scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
			}
		}
		QVERIFY( scheduler.refusedContentCells().isEmpty() );

		// Two distinct cells past capacity: both refused, both named.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity, 0, 4, 0 ) );
		QVERIFY( scheduler.publishSlotContent( expectedCapacity + 1, 2, 6, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		const QList<SessionScheduler::RefusedContentCell> refused =
			scheduler.refusedContentCells();
		QCOMPARE( refused.size(), 2 );
		QCOMPARE( refused[0].track, expectedCapacity );
		QCOMPARE( refused[0].scene, 0 );
		QCOMPARE( refused[0].patternId, 4 );
		QCOMPARE( refused[1].track, expectedCapacity + 1 );
		QCOMPARE( refused[1].scene, 2 );
		QCOMPARE( refused[1].patternId, 6 );

		// Re-publishing a known cell while full is a replacement, not a refusal.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity - 1, 0, 9, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.refusedContentCells().size(), 2 );

		// Free an entry: the first refused cell now installs and drops off the
		// refused list; the second is still refused and still named.
		QVERIFY( scheduler.publishSlotContent( expectedCapacity - 1, 0, -1, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.publishSlotContent( expectedCapacity, 0, 4, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		const QList<SessionScheduler::RefusedContentCell> remaining =
			scheduler.refusedContentCells();
		QCOMPARE( remaining.size(), 1 );
		QCOMPARE( remaining[0].track, expectedCapacity + 1 );
		QCOMPARE( remaining[0].scene, 2 );
		QCOMPARE( remaining[0].patternId, 6 );

		// And the once-refused cell really renders now.
		QVERIFY( scheduler.requestLaunch( expectedCapacity, 0,
			LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( expectedCapacity ).patternId, 4 );
	}

	//! (3537) Cell (0,0) is a real cell: the refused list must name it, not read
	//! it as an empty slot.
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

	//! (3537) A cell refused again is listed once, with its newest pattern.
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

	//! (3537) Past MaxRefusedContentCells the stalest refusals are evicted: the
	//! newest cells stay listed, and the count still says how many were refused.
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

	//! (3537) A project change forgets last project's refusals.
	void resetClearsRefusedCells()
	{
		SessionScheduler scheduler;
		QVERIFY( fillContentTable( scheduler, 0 ) );
		QVERIFY( publishApplied( scheduler, 140, 2, 6 ) );
		QCOMPARE( scheduler.refusedContentCells().size(), 1 );

		scheduler.reset();
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.refusedContentCells().isEmpty() );
	}

	/*! A cell with NOTHING to render does not take an entry of the fixed table.
	 *  The model publishes every cell of the grid, an empty one included, and the
	 *  table holds 128 entries: a grid one cell wider than that filled the whole
	 *  table with EMPTY cells, and the MIDI cell in the new column was refused and
	 *  played silently.
	 */
	void emptyCellsDoNotConsumeTheContentTable()
	{
		SessionScheduler scheduler;
		for( int scene = 0; scene < 200; ++scene )
		{
			// -1 is what an empty (or audio) cell publishes: nothing to render.
			QVERIFY( scheduler.publishSlotContent( 0, scene, -1, 0 ) );
		}
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		// A cell that DOES hold a pattern still fits, and is what plays.
		QVERIFY( scheduler.publishSlotContent( 0, 200, 7, 0 ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.requestLaunch( 0, 200, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 0 ).patternId, 7 );

		// And a cell that LOSES its pattern still stops rendering it: the entry
		// that exists is updated rather than left stale.
		QVERIFY( scheduler.publishSlotContent( 0, 200, -1, 0 ) );
		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 0 ).patternId, -1 );
	}

	// A cell that held a pattern and then lost it gives its table entry back.
	// Before this, the entry stayed (patternId -1), so churning real -> empty
	// across every entry of the table left it full of cells that render nothing.
	void aCellThatLosesItsPatternGivesItsEntryBack()
	{
		SessionSlotContentTable table;
		for( int scene = 0; scene < int( SessionSlotContentTable::Capacity ); ++scene )
		{
			QVERIFY( table.install( 0, scene, 7, 0 ) );
			QVERIFY( table.install( 0, scene, -1, 0 ) );
		}
		QCOMPARE( table.installedCount(), std::size_t( 0 ) );

		// The freed table takes a full set of distinct pattern cells, and no more.
		for( int scene = 0; scene < int( SessionSlotContentTable::Capacity ); ++scene )
		{
			QVERIFY2( table.install( 1, scene, 9, 0 ), "a freed table refused a pattern cell" );
		}
		QCOMPARE( table.installedCount(), SessionSlotContentTable::Capacity );
		QVERIFY( !table.install( 2, 0, 9, 0 ) );

		// Removing an entry from the middle keeps the others findable.
		QVERIFY( table.install( 1, 3, -1, 0 ) );
		QCOMPARE( table.installedCount(), SessionSlotContentTable::Capacity - 1 );
		QVERIFY( table.find( 1, 3 ) == nullptr );
		QVERIFY( table.find( 1, 4 ) != nullptr );
		QCOMPARE( table.find( 1, 4 )->patternId, 9 );
		QVERIFY( table.find( 1, int( SessionSlotContentTable::Capacity ) - 1 ) != nullptr );
		QVERIFY( table.install( 2, 0, 9, 0 ) );  // the freed entry is usable again
	}

	// An AUDIO cell publishes patternId -1 with its clip (WF-055). It holds something to render, so
	// it keeps its entry and its clip; only a cell with neither a pattern nor a clip gives it back.
	void anAudioCellWithoutAPatternKeepsItsEntryAndClip()
	{
		SessionSlotContentTable table;
		// The table only stores the clip's address and never reads it, so a sentinel address stands in
		// for a loaded SampleBuffer (constructing one needs a running Engine, which this test does not start).
		static int sentinel = 0;
		const auto* const clip = reinterpret_cast<const SampleBuffer*>(&sentinel);
		QVERIFY( table.install( 0, 0, -1, 0, false, 0, clip ) );
		QCOMPARE( table.installedCount(), std::size_t( 1 ) );
		QVERIFY( table.find( 0, 0 ) != nullptr );
		QCOMPARE( table.find( 0, 0 )->clip, clip );

		// Re-publishing the audio cell updates it in place rather than consuming a second entry.
		QVERIFY( table.install( 0, 0, -1, 0, false, 0, clip ) );
		QCOMPARE( table.installedCount(), std::size_t( 1 ) );

		// A cell that loses its clip and its pattern is empty again and gives its entry back.
		QVERIFY( table.install( 0, 0, -1, 0 ) );
		QCOMPARE( table.installedCount(), std::size_t( 0 ) );
	}

	//! 0.5.0 WF-060: a cell's own start inside its clip offsets where it plays, and a legato cell
	//! relaunched while it plays goes on from where it was instead of its top.
	void aCellStartsAtItsLoopStartAndALegatoRelaunchGoesOn()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 0, true, 48 ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		scheduler.processAudio( clock( 10 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 0 ).positionTicks ), 58 );  // 10 in, from 48
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 100 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 0 ).positionTicks ), 148 );  // not 48: it went on
	}

	//! A loop is measured from the cell's loop start, so wrapping must preserve that start.
	void aLoopWrapsBackToItsStart()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, 7, 96, false, 48 ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		scheduler.processAudio( clock( 48 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 0 ).positionTicks ), 96 );
		scheduler.processAudio( clock( 96 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 0 ).positionTicks ), 48 );
	}

	//! 0.5.0 WF-070: a playing cell jumps inside its clip at once; a cell that is not playing ignores it.
	void aPlayingCellJumps()
	{
		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 1, 0, 7, 0 ) );
		QVERIFY( scheduler.requestJump( 1, 0, 96 ) );  // not playing yet: nothing to move
		QVERIFY( scheduler.requestLaunch( 1, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		scheduler.processAudio( clock( 20 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 1 ).positionTicks ), 20 );
		QVERIFY( scheduler.requestJump( 1, 0, 96 ) );
		scheduler.processAudio( clock( 30 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 1 ).positionTicks ), 96 );
		scheduler.processAudio( clock( 40 ), kFramesPerPeriod );
		QCOMPARE( int( scheduler.playbackForColumn( 1 ).positionTicks ), 106 );
	}

	//! review-390ec761c: real -> empty churn across the whole table gives every entry
	//! back, so a later live cell still installs through the scheduler queue.
	void aCellThatGoesEmptyGivesItsEntryBackThroughTheScheduler()
	{
		SessionScheduler scheduler;
		for( int scene = 0; scene < int( SessionSlotContentTable::Capacity ); ++scene )
		{
			QVERIFY( scheduler.publishSlotContent( 0, scene, 7, 0 ) );
			QVERIFY( scheduler.publishSlotContent( 0, scene, -1, 0 ) );
		}
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		QVERIFY2( scheduler.publishSlotContent( 1, 0, 9, 0 ), "a churned table refused a live cell" );
		QVERIFY( scheduler.requestLaunch( 1, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 1 ).patternId, 9 );
	}

	//! 5349's reported path: a grid one cell wider than the table, with empty cells
	//! before the only MIDI cell, still publishes that clip instead of filling the
	//! table with the empties and refusing it.
	void aGridOfEmptyCellsLeavesTheTableForTheMidiCell()
	{
		const int midiScene = int( SessionSlotContentTable::Capacity );
		SessionModel model;
		model.setTrackCount( 1 );
		model.setSceneCount( midiScene + 1 );
		model.slot( 0, midiScene ).setPatternReference( 7 );

		SessionScheduler scheduler;
		QVERIFY( publishSessionSlotContent( scheduler, model ) > 0 );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.requestLaunch( 0, midiScene, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 0 ).patternId, 7 );
	}

	//! 4927: the command queue is bounded (CommandQueueCapacity) and nothing drains it on the model
	//! thread. A sparsely filled grid larger than the queue used to push one command per CELL, empty
	//! ones included, so the queue filled with "nothing to render" before the last cells were reached
	//! and their content (and the launch itself) was dropped. Only cells holding content cost a push.
	void aSparseGridLargerThanTheQueuePublishesEveryContentCell()
	{
		SessionModel model;
		model.setTrackCount( 40 );
		model.setSceneCount( 20 );
		QVERIFY( model.trackCount() * model.sceneCount() > int( SessionScheduler::CommandQueueCapacity ) );
		model.slot( 0, 0 ).setPatternReference( 3 );
		model.slot( 20, 10 ).setPatternReference( 5 );
		model.slot( 39, 19 ).setPatternReference( 7 );

		SessionScheduler scheduler;
		const std::uint64_t droppedBefore = scheduler.droppedCommands();
		QCOMPARE( publishSessionSlotContent( scheduler, model ), 3 );
		QCOMPARE( scheduler.droppedCommands(), droppedBefore );
		QCOMPARE( int( scheduler.commandQueueSpace() ), int( SessionScheduler::CommandQueueCapacity ) - 3 );

		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QVERIFY( scheduler.requestLaunch( 39, 19, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
		QCOMPARE( scheduler.playbackForColumn( 39 ).patternId, 7 );
	}

	//! new-p8-219: an audio cell publishes a negative pattern id WITH its clip and shape,
	//! and the view the renderer reads carries them instead of only the id.
	void anAudioCellCarriesItsClipToTheRenderPath()
	{
		static int sentinel = 0;
		const auto* const clip = reinterpret_cast<const SampleBuffer*>( &sentinel );
		SessionAudioShape shape;
		shape.gain = 0.5f;
		shape.loopStartFrames = 12;
		shape.loopLengthFrames = 34;

		SessionScheduler scheduler;
		QVERIFY( scheduler.publishSlotContent( 0, 0, -1, 0, false, 0, clip, shape ) );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( clock( 0 ), kFramesPerPeriod );

		const SessionSlotPlayback view = scheduler.playbackForColumn( 0 );
		QVERIFY( view.playing );
		QCOMPARE( view.patternId, -1 );
		QCOMPARE( view.clip, clip );
		QCOMPARE( view.audio.gain, 0.5f );
		QCOMPARE( view.audio.loopStartFrames, std::int64_t( 12 ) );
		QCOMPARE( view.audio.loopLengthFrames, std::int64_t( 34 ) );
	}
};

QTEST_MAIN( SessionPlaybackTest )
#include "SessionPlaybackTest.moc"
