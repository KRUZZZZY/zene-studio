/*
 * SessionFollow.cpp - Follow Action evaluation and Arrangement Record's
 *                     audio-thread side, as SessionScheduler members
 *                     (task #641, SPEC-zene-studio A3 / §4.1).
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
 */

/* WHY THIS IS ITS OWN TRANSLATION UNIT. It is the second half of the session
 * engine and it belongs to SessionScheduler, but src/core/SessionScheduler.cpp
 * is at the file-length ratchet (497 of 500 lines when this landed) and the
 * ratchet is not moved for convenience. Splitting by WHAT RUNS WHEN - the
 * launch state machine in SessionScheduler.cpp, the Follow Action evaluation and
 * the recorder feed here - is the same split the rest of this tree uses for its
 * large command groups, and it keeps the audio-path hook in the launch file to
 * one call.
 *
 * THE ONE INVARIANT THIS FILE EXISTS TO KEEP: everything in it runs on the audio
 * thread, inside SessionScheduler::advanceSlots(), and it allocates, locks and
 * syscalls nothing. Every loop is over fixed storage (m_active, m_followPlans);
 * the only writes to shared state are relaxed/release atomics. The pure
 * decisions it uses live in include/SessionFollow.h and the ring in
 * include/SessionArrangementRecorder.h, both of which a test drives directly.
 */

#include <cstddef>
#include <limits>

#include "MidiTakeCapture.h"
#include "SessionArrangementRecorder.h"
#include "SessionFollow.h"
#include "SessionScheduler.h"

namespace lmms
{

namespace
{

/*! The tick a Follow Action's outcome starts from: the ACTION TIME the clock
 *  has reached, which is `slot.followNextTick` at the moment of firing - the
 *  next action time is what advances by one step afterwards, not before. (An
 *  earlier revision subtracted the step here and reported every fire one step
 *  EARLY - 0 instead of 192 for the first fire on a one-bar chain - which
 *  SessionArrangementRecordTest::followStopEndsTheClip caught by measuring the
 *  tick the stop was recorded at.) */
tick_t actionTime( tick_t nextActionTick ) noexcept
{
	return nextActionTick;
}

} // namespace


// ---------------------------------------------------------------------------
// the model thread's half: installing a plan
// ---------------------------------------------------------------------------

bool SessionScheduler::requestFollowPlan( int track, int scene, const FollowPlan& plan ) noexcept
{
	Command command;
	command.track = track;
	command.scene = scene;
	command.type = LaunchCommandType::Follow;
	command.plan = plan;
	return enqueue( command );
}


// ---------------------------------------------------------------------------
// the audio thread's half
// ---------------------------------------------------------------------------

bool SessionScheduler::installFollowPlan( int track, int scene, const FollowPlan& plan ) noexcept
{
	// A cell already carrying a plan REPLACES it in place: re-arming a cell must
	// not consume a second slot of the fixed table, or a client that arms the
	// same cell twice would exhaust it.
	for( auto& installed : m_followPlans )
	{
		if( installed.track == track && installed.scene == scene )
		{
			if( plan.enabled )
			{
				installed.plan = plan;
			}
			else
			{
				// A disarmed plan does nothing, so its entry is GIVEN BACK rather
				// than left addressed to the cell. The free-entry loop below only
				// claims entries whose track is negative, so an entry that kept
				// its track and scene was unreachable again: 16 cells armed and
				// disarmed once each exhausted the table and every later plan was
				// refused (MaxFollowPlans).
				installed = InstalledFollowPlan();
			}
			recountArmedFollowCells();
			return true;
		}
	}
	if( !plan.enabled )
	{
		// Disarming a cell that carries no plan is not a failure and must not
		// consume an entry.
		recountArmedFollowCells();
		return true;
	}
	for( auto& installed : m_followPlans )
	{
		if( installed.track < 0 )
		{
			installed.track = track;
			installed.scene = scene;
			installed.plan = plan;
			recountArmedFollowCells();
			return true;
		}
	}
	return false;
}


void SessionScheduler::recountArmedFollowCells() noexcept
{
	int armed = 0;
	std::uint64_t mask = 0;
	for( const auto& installed : m_followPlans )
	{
		if( installed.track >= 0 && installed.plan.enabled && installed.plan.count > 0 )
		{
			++armed;
			if( installed.track < 8 && installed.scene >= 0 && installed.scene < 8 )
			{
				mask |= std::uint64_t{ 1 } << ( installed.track * 8 + installed.scene );
			}
		}
	}
	m_followArmed.store( armed, std::memory_order_relaxed );
	// One store each, both relaxed: the pair is a diagnostic reading, not a
	// synchronisation primitive (the same rule lastStartLine() follows). A
	// reader may therefore see the count and the mask from two different
	// installs; neither is used to gate anything.
	m_followArmedMask.store( mask, std::memory_order_relaxed );
}


const FollowPlan* SessionScheduler::planFor( int track, int scene ) const noexcept
{
	for( const auto& installed : m_followPlans )
	{
		if( installed.track == track && installed.scene == scene )
		{
			return &installed.plan;
		}
	}
	return nullptr;
}


tick_t SessionScheduler::legatoOriginFor( const ActiveSlot& slot ) const noexcept
{
	// A legato cell launched over another clip on its column continues that clip's phase; with
	// nothing playing there (or no legato), it counts from its own start. Audio thread.
	const SessionSlotContent* content = m_slotContent.find( slot.track, slot.scene );
	if( content == nullptr || !content->legato ) { return slot.state.startedTick; }
	// WF-060: relaunched while it still plays (the origin is cleared when it stops or is taken over).
	// Review W3-batchA #14 asked for '== startedTick' here; that breaks this very case - a relaunch has a new
	// startedTick by design (SessionPlaybackTest::aCellStartsAtItsLoopStartAndALegatoRelaunchGoesOn) - so not taken.
	if( slot.phaseOriginFor >= 0 ) { return slot.phaseOrigin; }
	for( const auto& other : m_active )
	{
		if( &other == &slot || other.track != slot.track ) { continue; }
		if( other.state.phase != SlotPhase::Playing && other.state.phase != SlotPhase::StopPending ) { continue; }
		return other.phaseOriginFor == other.state.startedTick ? other.phaseOrigin : other.state.startedTick;
	}
	return slot.state.startedTick;
}

void SessionScheduler::takeColumnOver( const ActiveSlot& slot ) noexcept
{
	// A column plays one clip at a time: a clip that starts stops whatever else was playing on
	// its track, at its own start tick (0.5.0: before, both stayed "playing" and the column
	// rendered whichever came first in the table). Audio thread, fixed storage.
	for( auto& other : m_active )
	{
		if( &other == &slot || other.track != slot.track ) { continue; }
		if( other.state.phase != SlotPhase::Playing && other.state.phase != SlotPhase::StopPending ) { continue; }
		other.state.phase = SlotPhase::Idle;
		other.state.held = false;
		other.phaseOriginFor = -1;
		m_recorder.recordStop( other.track, other.scene, slot.state.startedTick );
		m_audioRecorder.slotStopped( other.track, other.scene, slot.state.startedTick );  // WF-055
	}
}

void SessionScheduler::afterLaunchEvents( ActiveSlot& slot, const SessionClockContext& ctx,
	LaunchEvent event ) noexcept
{
	if( event == LaunchEvent::Started || event == LaunchEvent::Retriggered )
	{
		m_launches.fetch_add( 1, std::memory_order_relaxed );
		// The slot's own scheduled line, not this period's position, so two
		// clips launched for the same bar report the SAME line whatever
		// period noticed them; `observed` says how far past it we were.
		publishStart( slot.state.startedTick, ctx.positionTicks );
		// Follow Actions are measured from the start of THIS playback, and only
		// the engine knows when that was: a schedule carried over from an
		// earlier playback would fire the chain early.
		slot.followScheduled = false;
		slot.followNextTick = 0;
		slot.phaseOrigin = event == LaunchEvent::Started ? legatoOriginFor( slot ) : slot.state.startedTick;
		slot.phaseOriginFor = slot.state.startedTick;
		if( event == LaunchEvent::Started ) { takeColumnOver( slot ); }
		else { m_recorder.recordStop( slot.track, slot.scene, slot.state.startedTick ); }
		recordArrangementStart( slot.track, slot.scene, slot.state.startedTick );
		// WF-055: a cell recording a fixed length is given its stop now, at the line the take ends on.
		const tick_t length = event == LaunchEvent::Started
			? m_audioRecorder.slotStarted( slot.track, slot.scene, slot.state.startedTick, ctx.framesPerTick ) : 0;
		if( length > 0 )
		{
			slot.state.phase = SlotPhase::StopPending;
			slot.state.pendingTick = slot.state.startedTick + length;
		}
		return;
	}

	if( event == LaunchEvent::Stopped )
	{
		slot.phaseOriginFor = -1;
		m_recorder.recordStop( slot.track, slot.scene, slot.state.pendingTick );
		m_audioRecorder.slotStopped( slot.track, slot.scene, slot.state.pendingTick );  // WF-055
		return;
	}

	evaluateFollow( slot, ctx );
}


bool SessionScheduler::followActionDue( ActiveSlot& slot, tick_t step, tick_t positionTicks ) noexcept
{
	if( !slot.followScheduled )
	{
		// The first evaluation only SCHEDULES: the action time is one step after
		// the start, never the period that first noticed the slot.
		slot.followScheduled = true;
		slot.followNextTick = slot.state.startedTick + step;
		return false;
	}
	return positionTicks >= slot.followNextTick;
}

void SessionScheduler::evaluateFollow( ActiveSlot& slot, const SessionClockContext& ctx ) noexcept
{
	// The global toggle: off makes a chain INERT, not cleared - plans stay installed
	// and switching back resumes next period unchanged, so it is a performance control.
	if( !m_followEnabled.load( std::memory_order_relaxed ) ) { return; }
	// Playing, not governed by its launched row's chain (R5.2), and an enabled plan.
	const FollowPlan* plan = cellPlanFor( slot );
	if( plan == nullptr ) { return; }
	const tick_t step = followActionTicks( *plan, ctx.ticksPerBar );
	if( step <= 0 )
	{
		// No clock and no clip length: there is no action time to fire on, and
		// firing every period is the one behaviour that would be worse than
		// not firing at all.
		return;
	}
	if( !followActionDue( slot, step, ctx.positionTicks ) )
	{
		return;
	}

	FollowEval eval;
	eval.startedTick = slot.state.startedTick;
	eval.positionTicks = ctx.positionTicks;
	eval.ticksPerBar = ctx.ticksPerBar;
	eval.scene = slot.scene;
	// The grid's own height is what the action addresses, and the engine is not
	// given a grid object: the bound travels with the plan (see
	// FollowPlan::sceneCount).
	eval.sceneCount = plan->sceneCount;
	eval.rngUnit = followRandomUnit( m_followRng );
	eval.targetRngUnit = followRandomUnit( m_followRng );

	const FollowFire fire = decideFollowFire( *plan, eval );
	// The action time this evaluation has reached, taken BEFORE the advance so
	// the fire is reported at the tick it was scheduled for. `followNextTick`
	// is then moved on by exactly one step, so this action time fires once: an
	// outcome that does nothing still consumes its action time rather than being
	// re-decided every period.
	const tick_t firedAt = actionTime( slot.followNextTick );
	slot.followNextTick += step;

	if( fire.outcome == FollowOutcome::None )
	{
		return;
	}
	m_followFires.fetch_add( 1, std::memory_order_relaxed );
	publishFollowFire( fire, firedAt );

	switch( fire.outcome )
	{
		case FollowOutcome::Stop:
		{
			// The stop is recorded at the action time, not at the period that
			// noticed it - the same rule the start line follows.
			m_recorder.recordStop( slot.track, slot.scene, firedAt );
			slot.state.phase = SlotPhase::Idle;
			slot.state.held = false;
			return;
		}
		case FollowOutcome::Restart:
		{
			// PlayAgain: the cell starts over at its action time. This is
			// counted and published like any other start, so a session driven by
			// Follow Actions is as observable as one driven by the socket.
			//
			// Arrangement Record records NOTHING here, and that is deliberate: a
			// restart is the SAME playback continuing, so its arrangement clip
			// is the one span from the launch to the stop that ends it. A start
			// event here would open a second pair that only a later stop could
			// close, and a performance whose clips all restart would leave the
			// ring full of pairs that never complete.
			slot.state.startedTick = firedAt;
			++slot.state.startCount;
			slot.followScheduled = false;
			slot.followNextTick = 0;
			m_launches.fetch_add( 1, std::memory_order_relaxed );
			publishStart( firedAt, ctx.positionTicks );
			return;
		}
		case FollowOutcome::SwitchScene:
		{
			// Previous / Next / First / Last / Any / Other / Jump: the track
			// COLUMN moves to another cell, which is what a Follow Action means
			// in a grid (SPEC A1: session and arrangement content are mutually
			// exclusive per track, so a column plays one cell at a time).
			m_recorder.recordStop( slot.track, slot.scene, firedAt );
			slot.scene = fire.targetScene;
			slot.state = SlotLaunchState{};
			slot.state.phase = SlotPhase::Playing;
			slot.state.startedTick = firedAt;
			slot.state.startCount = 1;
			slot.followScheduled = false;
			slot.followNextTick = 0;
			// The mode and quantisation the target cell is played with are the
			// plan's own (filled from the cell the plan was armed on), so a
			// column that follows from one clip to the next keeps the behaviour
			// the client set up rather than a default it never chose.
			slot.mode = plan->launchMode;
			slot.quantisation = plan->quantisation;
			m_launches.fetch_add( 1, std::memory_order_relaxed );
			publishStart( firedAt, ctx.positionTicks );
			recordArrangementStart( slot.track, fire.targetScene, firedAt );
			return;
		}
		case FollowOutcome::Refused:
		case FollowOutcome::None:
		default:
			return;
	}
}

// ---------------------------------------------------------------------------
// the published reading: the model thread's whole view of the engine's state
// ---------------------------------------------------------------------------

/* WHY THESE BODIES ARE HERE AND NOT IN THE HEADER. They were inline accessors
 * until this task's reset path joined them, and include/SessionScheduler.h is at
 * the file-length ratchet: the accessors are one atomic load each, so an
 * out-of-line definition changes nothing a reader of the header needs except the
 * line budget, and the design they document is in this file and in
 * include/SessionFollow.h. */

int SessionScheduler::armedFollowCells() const noexcept
{
	return m_followArmed.load( std::memory_order_relaxed );
}


std::uint64_t SessionScheduler::armedFollowCellsMask() const noexcept
{
	return m_followArmedMask.load( std::memory_order_relaxed );
}


std::uint64_t SessionScheduler::followFires() const noexcept
{
	return m_followFires.load( std::memory_order_relaxed );
}


std::uint64_t SessionScheduler::lastFollowFire() const noexcept
{
	return m_lastFollowFire.load( std::memory_order_relaxed );
}


SessionArrangementRecorder& SessionScheduler::arrangementRecorder() noexcept
{
	return m_recorder;
}


const SessionArrangementRecorder& SessionScheduler::arrangementRecorder() const noexcept
{
	return m_recorder;
}


/*! DEFINED HERE (not in SessionArrangementRecorder.h) because it reads
 *  MidiTakeCapture's published wrap count, and that header is included by
 *  instrument tracks all over the tree - the recorder's own header stays
 *  out of it. Called once per scheduler period from advanceClock(), on the
 *  audio thread; the provider set by Song's constructor is read here and
 *  nowhere else. Bounded work: one relaxed atomic load, one provider call,
 *  scalar arithmetic - no allocation, lock or logging. */
void SessionArrangementRecorder::syncLoopClock() noexcept
{
	const std::uint32_t wraps = MidiTakeCapture::publishedWraps();
	if( !m_loopSeen )
	{
		m_loopSeen = true;
		m_lastWraps = wraps;
		return;
	}
	const std::int32_t delta = static_cast<std::int32_t>( wraps - m_lastWraps );
	m_lastWraps = wraps;
	if( delta <= 0 )
	{
		// No wrap since the last period (or the published counter went
		// backwards - a reset): nothing travelled, and the rebaseline above
		// keeps the next forward delta honest.
		return;
	}
	const tick_t length = m_loopLengthFn != nullptr ? m_loopLengthFn( m_loopLengthCtx ) : tick_t{ 0 };
	if( length <= 0 )
	{
		return;
	}
	// The length in effect now is the length the elapsed wraps travelled at:
	// Song publishes wraps and reads the timeline in the same period, and a
	// loop edit lands before the wrap it lengthens. Saturate rather than
	// overflow: the offset is only ever differenced, and landStopTick
	// clamps the landed tick again.
	const std::int64_t add = static_cast<std::int64_t>( delta ) * static_cast<std::int64_t>( length );
	constexpr std::int64_t kMaxOffset = std::numeric_limits<std::int64_t>::max() / 4;
	m_loopOffset = add > kMaxOffset - m_loopOffset ? kMaxOffset : m_loopOffset + add;
}


// ---------------------------------------------------------------------------
// the reset path - the performance's end, and the end of every plan with it
// ---------------------------------------------------------------------------

/*! DEFINED HERE rather than in src/core/SessionScheduler.cpp, which is at the
 *  file-length ratchet and where this function used to live. It belongs beside
 *  the Arrangement Record feed anyway: what this task changed about the reset is
 *  entirely about the recorder and the Follow Action tables.
 *
 *  Audio thread (called at the top of processAudio, before the clock advances),
 *  bounded loops over fixed storage, no allocation. */
bool SessionScheduler::consumeResetRequest() noexcept
{
	const std::uint32_t generation = m_resetGeneration.load( std::memory_order_acquire );
	if( generation == m_seenGeneration )
	{
		return false;
	}
	m_seenGeneration = generation;
	// Arrangement Record: a reset is the END of the performance for every slot
	// it drops, so each playing slot's stop is recorded first, at the clock the
	// reset was carried out at. Without this the ring would keep START events
	// whose stop never came - the open pairs session.arrangement_record_land
	// refuses to land - and session.back_to_arrangement, whose whole contract is
	// "the session stops and the performance can still be landed", would produce
	// exactly that.
	for( const auto& slot : m_active )
	{
		if( slot.track >= 0
			&& ( slot.state.phase == SlotPhase::Playing
				|| slot.state.phase == SlotPhase::StopPending ) )
		{
			m_recorder.recordStop( slot.track, slot.scene, m_positionTicks );
			m_audioRecorder.slotStopped( slot.track, slot.scene, m_positionTicks );  // WF-055
		}
	}
	for( auto& slot : m_active )
	{
		slot = ActiveSlot{};
	}
	for( auto& installed : m_followPlans )
	{
		installed = InstalledFollowPlan{};
	}
	resetSceneFollow();
	m_followArmed.store( 0, std::memory_order_relaxed );
	m_followArmedMask.store( 0, std::memory_order_relaxed );
	m_followFires.store( 0, std::memory_order_relaxed );
	m_lastFollowFire.store( 0, std::memory_order_relaxed );
	// Arrangement Record's ring is deliberately NOT cleared: the events it
	// already carries belong to the performance that has just ended, and the
	// caller lands them (the disarm path). Dropping them here is the data loss
	// the feature exists to prevent.
	m_positionTicks = 0;
	m_freeRunFrames = 0.0;
	m_wasRunning = false;
	// A project change starts a fresh session: the launch bookkeeping the
	// model thread can read goes back to zero with the launch state.
	m_launches.store( 0, std::memory_order_relaxed );
	m_lastStartLine.store( 0, std::memory_order_relaxed );
	m_lastStartObservedTick.store( 0, std::memory_order_relaxed );
	// The published cell content goes with the launch state (#597): a stale
	// entry would let a cell of the NEXT project render the previous project's
	// pattern. Bounded writes, no allocation - this runs on the audio thread.
	m_slotContent.clear();
	return true;
}


void SessionScheduler::publishFollowFire( const FollowFire& fire, tick_t tick ) noexcept
{
	// Moved here from the header for the ratchet reason publishStart() was.
	m_lastFollowFire.store( packFollowFire( fire.outcome, fire.chosenIndex,
		fire.targetScene, tick ), std::memory_order_relaxed );
}

// A relaxed store, read once per period: a toggle landing a period late is not wrong.
void SessionScheduler::setFollowActionsEnabled( bool enabled ) noexcept
{ m_followEnabled.store( enabled, std::memory_order_relaxed ); }

bool SessionScheduler::followActionsEnabled() const noexcept
{ return m_followEnabled.load( std::memory_order_relaxed ); }


void SessionScheduler::recordArrangementStart( int track, int scene, tick_t tick ) noexcept
{
	const SessionSlotContent* content = m_slotContent.find( track, scene );
	if( content == nullptr )
	{
		m_recorder.recordStart( track, scene, tick );
		return;
	}
	m_recorder.recordStart( track, scene, tick, content->patternId, content->clip );
}


void SessionScheduler::publishStart( tick_t line, tick_t observed ) noexcept
{
	// Moved here from the header (2026-09-28, board card #597): the header is AT
	// the whole-tree file-length limit, and this body belongs beside its one
	// caller, afterLaunchEvents(), which is defined in this file too.
	const std::uint64_t previous = m_lastStartLine.load( std::memory_order_relaxed );
	const std::uint32_t starts = startLineStarts( previous );
	const std::uint32_t count = ( startLineTick( previous ) == line && starts > 0 )
		? starts + 1 : 1;
	m_lastStartObservedTick.store( observed, std::memory_order_relaxed );
	// The pair goes in as ONE store, so a reader can never see the new line
	// with the old count (or the reverse) and conclude a synchronisation
	// that did not happen.
	m_lastStartLine.store( packStartLine( line, count ), std::memory_order_relaxed );
}

/*! The launch grid a quantisation value means, in ticks. MOVED here from
 *  SessionScheduler.cpp on 2026-09-28, unchanged apart from two new cases:
 *  that file crossed the whole-tree 500-line ratchet, and this one is where
 *  the launch bodies already live. */
tick_t quantisationTicks( LaunchQuantisation quantisation, tick_t ticksPerBar ) noexcept
{
	// One row per named grid: the quantum is ticksPerBar * multiplier / divisor. The
	// sub-bar grids are a FRACTION of a bar, which the integer bar counts cannot
	// express (the reason they carry their own enumerators rather than being derived
	// from a bar count). A table rather than a switch keeps the mapping one list.
	struct Grid { LaunchQuantisation value; tick_t multiplier; tick_t divisor; };
	static constexpr Grid Grids[] = {
		{ LaunchQuantisation::None, 0, 1 },
		{ LaunchQuantisation::EightBars, 8, 1 },
		{ LaunchQuantisation::FourBars, 4, 1 },
		{ LaunchQuantisation::TwoBars, 2, 1 },
		{ LaunchQuantisation::Half, 1, 2 },
		{ LaunchQuantisation::Quarter, 1, 4 },
		{ LaunchQuantisation::Eighth, 1, 8 },
		{ LaunchQuantisation::Sixteenth, 1, 16 },
	};
	if( ticksPerBar <= 0 )
	{
		return 0;
	}
	for( const Grid& grid : Grids )
	{
		if( grid.value == quantisation ) { return ticksPerBar * grid.multiplier / grid.divisor; }
	}
	// Bar, and Global - a pointer to the session default, not a length: a caller
	// that reaches here unresolved gets the session default's own default (one
	// bar, SessionModel::DefaultLaunchQuantisation).
	return ticksPerBar;
}

} // namespace lmms
