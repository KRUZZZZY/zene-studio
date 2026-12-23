/*
 * SessionScheduler.cpp - Session View launch scheduler and quantisation engine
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

#include "SessionScheduler.h"

#include <cmath>
#include <cstdint>
#include <limits>

namespace lmms
{

// ---------------------------------------------------------------------------
// Pure launch decision
// ---------------------------------------------------------------------------


LaunchQuantisation resolveQuantisation( LaunchQuantisation perClip,
	LaunchQuantisation sessionDefault ) noexcept
{
	if( perClip != LaunchQuantisation::Global )
	{
		return perClip;
	}
	if( sessionDefault == LaunchQuantisation::Global )
	{
		return SessionModel::DefaultLaunchQuantisation;
	}
	return sessionDefault;
}


tick_t launchTickAt( LaunchQuantisation quantisation, const SessionClockContext& ctx ) noexcept
{
	const tick_t quantum = quantisationTicks( quantisation, ctx.ticksPerBar );
	if( quantum <= 0 )
	{
		// None: no musical boundary to wait for - it takes effect at the tick
		// the audio thread is on right now.
		return ctx.positionTicks;
	}
	if( ctx.positionTicks <= 0 )
	{
		return 0;
	}
	// Ceiling to the next grid line, with a position already *on* a line
	// taking effect at that line.
	return ( ( ctx.positionTicks + quantum - 1 ) / quantum ) * quantum;
}

// ---------------------------------------------------------------------------
// Pure launch state machine
// ---------------------------------------------------------------------------

namespace
{

//! Schedules `state` to enter `phase` at `pendingTick`. Nothing else changes.
void scheduleAt( SlotLaunchState& state, SlotPhase phase, tick_t pendingTick ) noexcept
{
	state.phase = phase;
	state.pendingTick = pendingTick;
}


//! Trigger / Gate / Toggle / Repeat, press half.
void pressSlot( SlotLaunchState& state, LaunchMode mode, LaunchQuantisation quantisation,
	const SessionClockContext& ctx ) noexcept
{
	const tick_t at = launchTickAt( quantisation, ctx );

	switch( mode )
	{
		case LaunchMode::Toggle:
			// The second press decides the opposite of what is scheduled:
			// cancel a pending start, stop a playing clip, or cancel a
			// pending stop.
			if( state.phase == SlotPhase::LaunchPending )
			{
				state.phase = SlotPhase::Idle;
				return;
			}
			if( state.phase == SlotPhase::Playing )
			{
				state.held = false;
				scheduleAt( state, SlotPhase::StopPending, at );
				return;
			}
			if( state.phase == SlotPhase::StopPending )
			{
				state.phase = SlotPhase::Playing;
				return;
			}
			break;

		case LaunchMode::Gate:
		case LaunchMode::Repeat:
			// Held modes: the press arms the slot and the release is what ends
			// it - and what cancels it before it ever starts.
			state.held = true;
			break;

		case LaunchMode::Trigger:
		default:
			// Trigger ignores the release, so `held` stays false and only an
			// explicit stop ends it. A re-press of a playing slot re-launches
			// it from the grid line: same code path as the first press.
			break;
	}

	state.retriggerTicks = quantisationTicks( quantisation, ctx.ticksPerBar );
	scheduleAt( state, SlotPhase::LaunchPending, at );
}


//! Gate / Repeat, release half. Trigger and Toggle ignore the release.
void releaseSlot( SlotLaunchState& state, LaunchMode mode, LaunchQuantisation quantisation,
	const SessionClockContext& ctx ) noexcept
{
	if( mode == LaunchMode::Trigger || mode == LaunchMode::Toggle )
	{
		return;
	}
	state.held = false;
	if( state.phase == SlotPhase::LaunchPending )
	{
		// Released before the launch fired: it never plays at all.
		state.phase = SlotPhase::Idle;
		return;
	}
	if( state.phase == SlotPhase::Playing )
	{
		scheduleAt( state, SlotPhase::StopPending, launchTickAt( quantisation, ctx ) );
	}
}


//! Explicit stop, whatever the mode. A slot that never started stays idle.
void stopSlot( SlotLaunchState& state, LaunchQuantisation quantisation,
	const SessionClockContext& ctx ) noexcept
{
	state.held = false;
	if( state.phase == SlotPhase::Idle )
	{
		return;
	}
	scheduleAt( state, SlotPhase::StopPending, launchTickAt( quantisation, ctx ) );
}


//! Repeat, still held: moves `state` onto the last grid line at or before the
//! clock, and says whether it did.
//!
//! The clock does not always advance one grid step per audio period: a
//! transport seek crosses several lines between two periods. Stepping by one
//! line then makes the clip emit a start for every missed line - one per audio
//! period, on lines already in the past - and leaves its phase behind the
//! clock. So the step is the whole number of lines between the line the clip
//! is on and the clock, which is zero until the next line is due.
//!
//! The line taken is never past `positionTicks`, and both are `tick_t`
//! (32-bit, include/LmmsTypes.h:35), so it is representable without the 33-bit
//! sum the one-line form needed a range guard for.
bool retriggerOnLatestDueGridLine( SlotLaunchState& state, tick_t positionTicks ) noexcept
{
	const std::int64_t step = static_cast<std::int64_t>( state.retriggerTicks );
	if( step <= 0 )
	{
		return false;
	}
	const std::int64_t start = static_cast<std::int64_t>( state.startedTick );
	const std::int64_t lines
		= ( static_cast<std::int64_t>( positionTicks ) - start ) / step;
	if( lines <= 0 )
	{
		return false;
	}
	state.startedTick = static_cast<tick_t>( start + lines * step );
	++state.startCount;
	return true;
}

} // namespace


void applyLaunchCommand( SlotLaunchState& state, LaunchMode mode,
	LaunchQuantisation quantisation, LaunchCommandType command,
	const SessionClockContext& ctx ) noexcept
{
	switch( command )
	{
		case LaunchCommandType::Press:
			pressSlot( state, mode, quantisation, ctx );
			return;
		case LaunchCommandType::Release:
			releaseSlot( state, mode, quantisation, ctx );
			return;
		case LaunchCommandType::Follow:
			// A plan install touches no launch state; drainCommands() handles it
			// before reaching here. Named explicitly rather than left to
			// `default`, which would stop the slot (task #641).
			return;
		case LaunchCommandType::Stop:
		default:
			stopSlot( state, quantisation, ctx );
			return;
	}
}


LaunchEvent advanceLaunchState( SlotLaunchState& state, LaunchMode mode,
	const SessionClockContext& ctx ) noexcept
{
	if( state.phase == SlotPhase::LaunchPending && ctx.positionTicks >= state.pendingTick )
	{
		state.phase = SlotPhase::Playing;
		state.startedTick = state.pendingTick;
		++state.startCount;
		return LaunchEvent::Started;
	}

	if( state.phase == SlotPhase::StopPending && ctx.positionTicks >= state.pendingTick )
	{
		state.phase = SlotPhase::Idle;
		state.held = false;
		return LaunchEvent::Stopped;
	}

	// Repeat is the only mode that restarts on its own: while the trigger is
	// held the clip starts over at every grid line (Gate would sit on the one
	// launch; Trigger would not restart at all).
	if( mode == LaunchMode::Repeat && state.phase == SlotPhase::Playing && state.held
		&& state.retriggerTicks > 0 )
	{
		// The line the clock has reached - and the whole lines it jumped over
		// - live in retriggerOnLatestDueGridLine(): no line due means no
		// retrigger.
		if( retriggerOnLatestDueGridLine( state, ctx.positionTicks ) )
		{
			return LaunchEvent::Retriggered;
		}
	}

	return LaunchEvent::None;
}

// ---------------------------------------------------------------------------
// The engine
// ---------------------------------------------------------------------------

bool SessionScheduler::enqueue( const Command& command ) noexcept
{
	Command tagged = command;
	tagged.generation = m_resetGeneration.load( std::memory_order_acquire );
	if( m_queue.push( tagged ) )
	{
		return true;
	}
	m_dropped.fetch_add( 1, std::memory_order_relaxed );
	return false;
}


bool SessionScheduler::requestLaunch( int track, int scene, LaunchMode mode,
	LaunchQuantisation quantisation ) noexcept
{
	return enqueue( Command{ track, scene, LaunchCommandType::Press, mode, quantisation } );
}


bool SessionScheduler::requestRelease( int track, int scene, LaunchMode mode,
	LaunchQuantisation quantisation ) noexcept
{
	return enqueue( Command{ track, scene, LaunchCommandType::Release, mode, quantisation } );
}


bool SessionScheduler::requestStop( int track, int scene, LaunchMode mode,
	LaunchQuantisation quantisation ) noexcept
{
	return enqueue( Command{ track, scene, LaunchCommandType::Stop, mode, quantisation } );
}


void SessionScheduler::reset() noexcept
{
	m_audioRecorder.requestResetDisarm();  // new-p10-368: the take armed for a launch this drops goes with it
	m_resetGeneration.fetch_add( 1, std::memory_order_release );
}


SessionScheduler::ActiveSlot* SessionScheduler::findSlot( int track, int scene ) noexcept
{
	for( auto& slot : m_active )
	{
		if( slot.track == track && slot.scene == scene )
		{
			return &slot;
		}
	}
	return nullptr;
}


SessionScheduler::ActiveSlot* SessionScheduler::claimSlot( int track, int scene ) noexcept
{
	for( auto& slot : m_active )
	{
		if( slot.track < 0 )
		{
			slot = ActiveSlot{};
			slot.track = track;
			slot.scene = scene;
			return &slot;
		}
	}
	return nullptr;
}


void SessionScheduler::drainCommands( const SessionClockContext& snapshot, SessionClockContext& ctx,
	std::size_t budget ) noexcept
{
	// Bounded by the period's budget: a producer that refills slots as they
	// open must not keep the audio callback in this loop. What is left stays
	// queued, in order, for the next period.
	Command command;
	for( std::size_t drained = 0; drained < budget && m_queue.pop( command ); ++drained )
	{
		// Q050-489: judged AFTER the pop. A reset asked for by now is carried out first - its generation is read
		// after this command's push was observed, so a reset that preceded the push is seen - with the clock set
		// as the period's own start would have set it. Then the command applies only if no reset came after it was
		// queued: a pre-reset command is dropped with what the reset dropped, a post-reset one is kept.
		if( consumeResetRequest() )
		{
			advanceClock( snapshot, 0 );
			ctx.positionTicks = m_positionTicks;
		}
		m_processed.fetch_add( 1, std::memory_order_relaxed );
		if( command.generation == m_seenGeneration ) { applyCommand( command, ctx ); }
	}
}


void SessionScheduler::applyCommand( const Command& command, const SessionClockContext& ctx ) noexcept
{
	if( command.type == LaunchCommandType::Follow )
	{
		// A plan install, not a launch: it is stored for the cell and read
		// by any playback of it (task #641). Counted like a dropped press
		// when there is no free entry.
		if( !installFollowPlan( command.track, command.scene, command.plan ) )
		{
			m_dropped.fetch_add( 1, std::memory_order_relaxed );
		}
		return;
	}
	// R5.2's two scene commands and WF-070's jump (SessionSceneFollow.cpp).
	if( applySceneCommand( command, ctx ) ) { return; }
	if( command.type == LaunchCommandType::Content )
	{
		// Content, not a launch: stored for the cell and read by the render
		// path (#597). Touches no launch state. Counted like a dropped press
		// when the fixed table has no free entry, so a cell that was queued
		// but never installed cannot be mistaken for a published one - and
		// named in the refused-cell slots (3537), because the count alone cannot
		// say WHICH cell was not published. A successful install (including
		// a replacement or an empty publish) clears any earlier refusal of
		// the same cell: it is published now.
		if( applySlotContent( command.content ) )
		{
			noteContentInstalled( command.content );
		}
		else
		{
			m_dropped.fetch_add( 1, std::memory_order_relaxed );
			noteRefusedContentCell( command.content );
		}
		return;
	}
	ActiveSlot* slot = findSlot( command.track, command.scene );

	if( command.type == LaunchCommandType::Press )
	{
		if( slot == nullptr )
		{
			slot = claimSlot( command.track, command.scene );
		}
		if( slot == nullptr )
		{
			// No free entry: the press is lost rather than allocated for.
			m_dropped.fetch_add( 1, std::memory_order_relaxed );
			return;
		}
		// The mode and quantisation of the *press* decide how the slot
		// behaves; a Release/Stop later uses what was stored here, so a
		// model edit mid-launch cannot half-apply.
		slot->mode = command.mode;
		slot->quantisation = command.quantisation;
	}
	else if( slot == nullptr )
	{
		// Nothing is launched on that slot, so a release or stop is a
		// no-op (in particular a Gate release never seen by a press).
		return;
	}

	applyLaunchCommand( slot->state, slot->mode, slot->quantisation,
		command.type, ctx );
}


//! consumeResetRequest() is DEFINED in src/core/SessionFollow.cpp: the reset
//! records the stop of every slot it ends (the engine half of
//! session.back_to_arrangement) and clears the Follow Action bookkeeping, so it
//! lives beside the code it feeds. This file is at the file-length ratchet.


void SessionScheduler::advanceClock( const SessionClockContext& snapshot,
	f_cnt_t framesThisPeriod ) noexcept
{
	// The session clock is its own domain (SPEC A2). While the song transport
	// runs the session clock follows it, so launches land on the arrangement's
	// grid lines; while it is stopped the session clock free-runs, so a launch
	// can still be scheduled with no transport at all.
	// Arrangement Record's loop distance (Song::enforceLoop's running total)
	// is taken here, AFTER consumeResetRequest (processAudio's first step): a
	// reset stop recorded at the previous period's tick then keeps the
	// previous period's stamp, so tick and stamp describe the same point of
	// the timeline even when the reset is processed in the first period
	// after a wrap.
	m_recorder.setLoopOffset( snapshot.loopDistance );
	if( snapshot.transportRunning )
	{
		m_positionTicks = snapshot.positionTicks;
		m_wasRunning = true;
		return;
	}
	// A NaN or infinite framesPerTick passes `<= 0.0f` (every comparison with
	// NaN is false) and must not reach the integer conversion below.
	if( !std::isfinite( snapshot.framesPerTick ) || snapshot.framesPerTick <= 0.0f )
	{
		return;
	}
	if( m_wasRunning )
	{
		m_freeRunFrames = static_cast<double>( m_positionTicks )
			* static_cast<double>( snapshot.framesPerTick );
		m_wasRunning = false;
	}
	m_freeRunFrames += static_cast<double>( framesThisPeriod );
	const double ticks = m_freeRunFrames / static_cast<double>( snapshot.framesPerTick );
	// Free-run frames grow without bound, so the quotient can leave tick_t's
	// range: converting such a double is undefined. Saturate at the limit.
	m_positionTicks = ticks >= static_cast<double>( std::numeric_limits<tick_t>::max() )
		? std::numeric_limits<tick_t>::max() : static_cast<tick_t>( ticks );
}


void SessionScheduler::advanceSlots( const SessionClockContext& ctx ) noexcept
{
	for( auto& slot : m_active )
	{
		if( slot.track < 0 )
		{
			continue;
		}
		const LaunchEvent event = advanceLaunchState( slot.state, slot.mode, ctx );
		// Counters, the published start line, the Follow Action schedule and
		// Arrangement Record's ring - one place, so they cannot disagree about
		// what happened this period (src/core/SessionFollow.cpp).
		afterLaunchEvents( slot, ctx, event );
		if( slot.state.phase == SlotPhase::Idle )
		{
			// Finished (or cancelled): give the entry back so the table stays
			// a fixed bound rather than growing with the launch traffic.
			slot = ActiveSlot{};
		}
	}
}


void SessionScheduler::processAudio( const SessionClockContext& snapshot,
	f_cnt_t framesThisPeriod ) noexcept
{
	consumeResetRequest();
	advanceClock( snapshot, framesThisPeriod );

	SessionClockContext ctx = snapshot;
	ctx.positionTicks = m_positionTicks;

	drainCommands( snapshot, ctx, CommandQueueCapacity );
	advanceSlots( ctx );
	evaluateSceneFollow( ctx );
	publishColumns();
}


bool SessionScheduler::trackIsSessionActive( int track ) const noexcept
{
	for( const auto& slot : m_active )
	{
		// StopPending counts as active: the clip has not stopped yet, so the
		// track is still taken over until the scheduled stop fires. A pending
		// retrigger also retains the current take until its grid line.
		if( slot.track == track
			&& ( slot.state.phase == SlotPhase::Playing
				|| slot.state.phase == SlotPhase::StopPending
				|| ( slot.state.phase == SlotPhase::LaunchPending
					&& slot.state.startCount > 0 ) ) )
		{
			return true;
		}
	}
	return false;
}


SlotPhase SessionScheduler::slotPhase( int track, int scene ) const noexcept
{
	for( const auto& slot : m_active )
	{
		if( slot.track == track && slot.scene == scene )
		{
			return slot.state.phase;
		}
	}
	return SlotPhase::Idle;
}


int SessionScheduler::activeSlotCount() const noexcept
{
	int count = 0;
	for( const auto& slot : m_active )
	{
		if( slot.track >= 0 )
		{
			++count;
		}
	}
	return count;
}

} // namespace lmms
