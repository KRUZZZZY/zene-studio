/*
 * SessionSceneFollow.cpp - R5.2: Follow Action chains on SCENES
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

/* A cell's chain moves ONE column (SessionFollow.cpp). A scene's chain moves the ROW: when
 * a scene is launched as a row (session.launch_scene -> requestSceneLaunch) and it carries
 * an installed chain, then at the chain's action time every column still playing that row
 * stops, restarts, or moves to the target row together, on one grid line. While it runs it
 * takes precedence over the chains of the cells in that row (sceneOverrides, consulted by
 * evaluateFollow) - two chains deciding for one column at once would be two answers.
 *
 * The decision is the same pure function the cells use (decideFollowFire, SessionFollow.h),
 * so the ten action types, the chance weighting and the timing rule mean the same thing on
 * a row as on a cell. Linked timing is the row's LONGEST cell loop (the plan's
 * clipLengthTicks, filled by the command), falling back to one bar.
 *
 * The chain ends - without firing - when the row it follows has no column left playing
 * (a stop_all, or every column launched elsewhere), and on a reset. Everything here runs on
 * the audio thread over fixed tables: no allocation, no lock (AGENTS.md rule 4).
 */

#include <array>
#include <cstdint>

#include "SessionArrangementRecorder.h"
#include "SessionFollow.h"
#include "SessionScheduler.h"

namespace lmms
{

// ---------------------------------------------------------------------------
// the model thread's half
// ---------------------------------------------------------------------------

bool SessionScheduler::requestSceneFollowPlan( int scene, const FollowPlan& plan ) noexcept
{
	Command command;
	command.scene = scene;
	command.type = LaunchCommandType::SceneFollow;
	command.plan = plan;
	return enqueue( command );
}


bool SessionScheduler::requestSceneLaunch( int scene, LaunchQuantisation quantisation ) noexcept
{
	Command command;
	command.scene = scene;
	command.type = LaunchCommandType::SceneLaunch;
	command.quantisation = quantisation;
	return enqueue( command );
}


int SessionScheduler::activeScene() const noexcept
{
	return m_activeSceneReading.load( std::memory_order_relaxed );
}


int SessionScheduler::armedFollowScenes() const noexcept
{
	return m_armedScenes.load( std::memory_order_relaxed );
}


std::uint64_t SessionScheduler::sceneFollowFires() const noexcept
{
	return m_sceneFollowFires.load( std::memory_order_relaxed );
}

// ---------------------------------------------------------------------------
// the audio thread's half
// ---------------------------------------------------------------------------

bool SessionScheduler::installScenePlan( int scene, const FollowPlan& plan ) noexcept
{
	// A scene already carrying a plan REPLACES it in place; disarming one that carries
	// none consumes nothing (installFollowPlan's two rules).
	InstalledScenePlan* target = sceneEntry( scene, plan.enabled );
	if( target == nullptr ) { return !plan.enabled; }
	if( !plan.enabled )
	{
		// A DISABLED plan does nothing, so its entry is GIVEN BACK rather than
		// left addressed to the scene - the same rule installFollowPlan follows
		// for a cell. The free-entry loop only claims entries whose scene is
		// negative, so an entry that kept its scene was unreachable again: 16
		// scenes armed and disabled once each exhausted the table and every
		// later plan was refused (applySceneCommand counts that as a drop).
		*target = InstalledScenePlan{};
	}
	else
	{
		target->scene = scene;
		target->plan = plan;
	}
	int armed = 0;
	for( const auto& installed : m_scenePlans )
	{
		armed += installed.scene >= 0 && installed.plan.enabled && installed.plan.count > 0 ? 1 : 0;
	}
	m_armedScenes.store( armed, std::memory_order_relaxed );
	return true;
}


SessionScheduler::InstalledScenePlan* SessionScheduler::sceneEntry( int scene, bool claimFree ) noexcept
{
	for( auto& installed : m_scenePlans )
	{
		if( installed.scene == scene ) { return &installed; }
	}
	if( !claimFree ) { return nullptr; }
	for( auto& installed : m_scenePlans )
	{
		if( installed.scene < 0 ) { return &installed; }
	}
	return nullptr;
}


const FollowPlan* SessionScheduler::scenePlanFor( int scene ) const noexcept
{
	for( const auto& installed : m_scenePlans )
	{
		if( installed.scene == scene && installed.plan.enabled && installed.plan.count > 0 )
		{
			return &installed.plan;
		}
	}
	return nullptr;
}


bool SessionScheduler::sceneOverrides( const ActiveSlot& slot ) const noexcept
{
	return m_activeScene >= 0 && slot.scene == m_activeScene && scenePlanFor( m_activeScene ) != nullptr;
}


bool SessionScheduler::applySceneCommand( const Command& command, const SessionClockContext& ctx ) noexcept
{
	// 0.5.0 WF-070: the jump rides on the same "not a press, release or stop" path (SessionPlayback.cpp).
	if( applyJump( command ) ) { return true; }
	if( command.type == LaunchCommandType::SceneLaunch )
	{
		startScene( command.scene, launchTickAt( command.quantisation, ctx ) );
		return true;
	}
	if( command.type != LaunchCommandType::SceneFollow ) { return false; }
	// Counted like a dropped press when the fixed table has no free entry.
	if( !installScenePlan( command.scene, command.plan ) ) { m_dropped.fetch_add( 1, std::memory_order_relaxed ); }
	return true;
}


const FollowPlan* SessionScheduler::cellPlanFor( const ActiveSlot& slot ) const noexcept
{
	// A launched row with a chain of its own moves the whole row; the cell's chain would
	// move one column out from under it.
	if( slot.state.phase != SlotPhase::Playing || sceneOverrides( slot ) ) { return nullptr; }
	const FollowPlan* plan = planFor( slot.track, slot.scene );
	return plan != nullptr && plan->enabled && plan->count > 0 ? plan : nullptr;
}


void SessionScheduler::startScene( int scene, tick_t startTick ) noexcept
{
	m_activeScene = scene;
	m_sceneStartTick = startTick;
	m_sceneFollowScheduled = false;
	m_sceneFollowNext = 0;
	m_activeSceneReading.store( scene, std::memory_order_relaxed );
}


void SessionScheduler::resetSceneFollow() noexcept
{
	for( auto& installed : m_scenePlans ) { installed = InstalledScenePlan{}; }
	startScene( -1, 0 );
	m_armedScenes.store( 0, std::memory_order_relaxed );
	m_sceneFollowFires.store( 0, std::memory_order_relaxed );
}


void SessionScheduler::evaluateSceneFollow( const SessionClockContext& ctx ) noexcept
{
	const FollowPlan* plan = dueScenePlan( ctx );
	if( plan == nullptr ) { return; }
	if( !rowPlaying( m_activeScene ) )
	{
		// Nothing of the row is left to move: the chain ends rather than firing into
		// an empty row every action time.
		startScene( -1, 0 );
		return;
	}
	FollowEval eval;
	eval.startedTick = m_sceneStartTick;
	eval.positionTicks = ctx.positionTicks;
	eval.ticksPerBar = ctx.ticksPerBar;
	eval.scene = m_activeScene;
	eval.sceneCount = plan->sceneCount;
	eval.rngUnit = followRandomUnit( m_followRng );
	eval.targetRngUnit = followRandomUnit( m_followRng );
	const FollowFire fire = decideFollowFire( *plan, eval );
	// Reported at the tick it was scheduled for, then moved on by one step, so an
	// outcome that does nothing still consumes its action time (the cells' rule).
	//! Due (dueScenePlan gated it), so the wide deadline lies inside
	//! tick_t's range and the cast is exact.
	const tick_t firedAt = static_cast<tick_t>( m_sceneFollowNext );
	m_sceneFollowNext += followActionTicks( *plan, ctx.ticksPerBar );
	if( fire.outcome == FollowOutcome::None ) { return; }
	m_followFires.fetch_add( 1, std::memory_order_relaxed );
	m_sceneFollowFires.fetch_add( 1, std::memory_order_relaxed );
	publishFollowFire( fire, firedAt );
	applySceneFire( fire, firedAt, ctx );
}


//! The launched row's plan when its action time has come, else nullptr. The first due
//! evaluation only SCHEDULES (one step after the row's start line), as a cell's does.
const FollowPlan* SessionScheduler::dueScenePlan( const SessionClockContext& ctx ) noexcept
{
	if( m_activeScene < 0 || !m_followEnabled.load( std::memory_order_relaxed ) ) { return nullptr; }
	const FollowPlan* plan = scenePlanFor( m_activeScene );
	// The row has not started yet (its presses are still pending): nothing to time.
	if( plan == nullptr || ctx.positionTicks < m_sceneStartTick ) { return nullptr; }
	const tick_t step = followActionTicks( *plan, ctx.ticksPerBar );
	if( step <= 0 ) { return nullptr; }
	if( !m_sceneFollowScheduled )
	{
		m_sceneFollowScheduled = true;
		m_sceneFollowNext = followDeadlineTick( m_sceneStartTick, step );
		return nullptr;
	}
	return static_cast<std::int64_t>( ctx.positionTicks ) >= m_sceneFollowNext ? plan : nullptr;
}


namespace
{

//! Playing, or stop scheduled but not yet fired: the clip still sounds.
bool slotStillSounds( SlotPhase phase ) noexcept
{
	return phase == SlotPhase::Playing || phase == SlotPhase::StopPending;
}

} // namespace


bool SessionScheduler::rowPlaying( int scene ) const noexcept
{
	// StopPending still sounds the row - its stop has not fired yet (the same
	// active reading trackIsSessionActive() publishes) - so a row of only
	// stop-pending columns is still a row left playing, not an abandoned one.
	for( const auto& slot : m_active )
	{
		if( slot.track >= 0 && slot.scene == scene && slotStillSounds( slot.state.phase ) ) { return true; }
	}
	return false;
}


bool SessionScheduler::switchTargetHasContent( const ActiveSlot& slot, int targetScene ) const noexcept
{
	// An empty target cell has no published content (the launch commands refuse/skip
	// empty cells, and a follow fire bypasses them). A switch to the scene the slot
	// already plays is a restart of that cell, so it needs no target content.
	return targetScene == slot.scene || m_slotContent.find( slot.track, targetScene ) != nullptr;
}


bool SessionScheduler::applySceneFireToSlot( ActiveSlot& slot, const FollowFire& fire, tick_t firedAt ) noexcept
{
	if( fire.outcome == FollowOutcome::Stop )
	{
		m_recorder.recordStop( slot.track, slot.scene, firedAt );
		slot.state.phase = SlotPhase::Idle;
		slot.state.held = false;
		return false;
	}
	if( fire.outcome == FollowOutcome::SwitchScene )
	{
		// Moving into an empty target would report a silent cell as playing, so
		// the column stops instead - the same end as a cell that lost its clip.
		if( !switchTargetHasContent( slot, fire.targetScene ) )
		{
			m_recorder.recordStop( slot.track, slot.scene, firedAt );
			slot.state.phase = SlotPhase::Idle;
			slot.state.held = false;
			slot.phaseOriginFor = -1;
			return false;
		}
		m_recorder.recordStop( slot.track, slot.scene, firedAt );
		slot.scene = fire.targetScene;
		slot.state = SlotLaunchState{};
		slot.state.phase = SlotPhase::Playing;
		slot.state.startCount = 1;
		recordArrangementStart( slot.track, fire.targetScene, firedAt );
	}
	else
	{
		// PlayAgain: the same playback continues, so Arrangement Record records
		// nothing (the cells' Restart rule, SessionFollow.cpp). A stop-pending
		// column's scheduled stop is cancelled by the restart: back to Playing
		// with no pending transition left to fire underneath it.
		slot.state.phase = SlotPhase::Playing;
		slot.state.pendingTick = 0;
		++slot.state.startCount;
	}
	slot.state.startedTick = firedAt;
	slot.followScheduled = false;
	slot.followNextTick = 0;
	return true;
}


void SessionScheduler::applySceneFire( const FollowFire& fire, tick_t firedAt,
	const SessionClockContext& ctx ) noexcept
{
	if( fire.outcome == FollowOutcome::Refused ) { return; }
	const int row = m_activeScene;
	for( auto& slot : m_active )
	{
		// StopPending columns still sound the row, so the fire moves them with
		// the rest rather than leaving the row split across two scenes.
		if( slot.track < 0 || slot.scene != row || !slotStillSounds( slot.state.phase ) ) { continue; }
		if( !applySceneFireToSlot( slot, fire, firedAt ) ) { continue; }
		m_launches.fetch_add( 1, std::memory_order_relaxed );
		publishStart( firedAt, ctx.positionTicks );
	}
	// The launched row is wherever a slot is still playing after the fire: the
	// switch target, or the same row for PlayAgain. None left playing there -
	// a Stop, or a switch whose every column stopped on an empty target - ends
	// the launched row (and its chain) rather than naming an empty row.
	const int nextScene = fire.outcome == FollowOutcome::SwitchScene ? fire.targetScene : row;
	if( rowPlaying( nextScene ) ) { startScene( nextScene, firedAt ); }
	else { startScene( -1, 0 ); }
}

// ---------------------------------------------------------------------------
// R5.3: the per-column reading the clip-launch grid draws from
// ---------------------------------------------------------------------------

namespace
{

//! 0 is idle; otherwise (phase << 16) | scene, scene < 65536 (the grid clamps at 512).
std::uint32_t packColumn( SlotPhase phase, int scene ) noexcept
{
	return phase == SlotPhase::Idle || scene < 0 ? 0u
		: ( static_cast<std::uint32_t>( phase ) << 16 ) | ( static_cast<std::uint32_t>( scene ) & 0xffffu );
}

//! Files one slot's packed word under its column: a launch waiting for its grid line goes to
//! @a pending (the last one wins); a Playing slot goes to @a sounding and wins over a
//! StopPending one, which only fills an empty @a sounding.
void filePackedSlot( SlotPhase phase, std::uint32_t value, std::uint32_t& sounding,
	std::uint32_t& pending ) noexcept
{
	if( value == 0 ) { return; }
	if( phase == SlotPhase::LaunchPending ) { pending = value; }
	else if( phase == SlotPhase::Playing ) { sounding = value; }
	else if( phase == SlotPhase::StopPending && sounding == 0 ) { sounding = value; }
}

} // namespace


void SessionScheduler::publishColumns() noexcept
{
	// A column can hold a sounding cell and a launch queued behind it (a launch at the next
	// bar). Two words per column keep both: the low word is the clip sounding on the column
	// (the pending launch when nothing sounds), the high word the launch queued behind the
	// sounding clip. The grid paints the audible clip as playing and the queued one as
	// launching, and the column Stop reaches both (new-p8-220).
	std::array<std::uint32_t, PublishedColumns> sounding{};
	std::array<std::uint32_t, PublishedColumns> pending{};
	for( const auto& slot : m_active )
	{
		if( slot.track < 0 || slot.track >= PublishedColumns ) { continue; }
		const auto column = static_cast<std::size_t>( slot.track );
		filePackedSlot( slot.state.phase, packColumn( slot.state.phase, slot.scene ),
			sounding[column], pending[column] );
	}
	for( std::size_t column = 0; column < sounding.size(); ++column )
	{
		const std::uint32_t low = sounding[column] != 0 ? sounding[column] : pending[column];
		const std::uint32_t high = sounding[column] != 0 ? pending[column] : 0u;
		m_columnStates[column].store( ( static_cast<std::uint64_t>( high ) << 32 ) | low,
			std::memory_order_relaxed );
	}
}


SessionScheduler::ColumnState SessionScheduler::columnState( int track ) const noexcept
{
	ColumnState state;
	if( track < 0 || track >= PublishedColumns ) { return state; }
	const std::uint64_t word = m_columnStates[static_cast<std::size_t>( track )].load( std::memory_order_relaxed );
	const auto value = static_cast<std::uint32_t>( word & 0xffffffffu );
	const auto queued = static_cast<std::uint32_t>( word >> 32 );
	if( value == 0 ) { return state; }
	state.phase = static_cast<SlotPhase>( value >> 16 );
	state.scene = static_cast<int>( value & 0xffffu );
	if( queued != 0 ) { state.queuedScene = static_cast<int>( queued & 0xffffu ); }
	return state;
}

} // namespace lmms
