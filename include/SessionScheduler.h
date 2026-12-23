/*
 * SessionScheduler.h - Session View launch scheduler and quantisation engine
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

#ifndef LMMS_SESSION_SCHEDULER_H
#define LMMS_SESSION_SCHEDULER_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include <QtCore/QList>

#include "LmmsTypes.h"
#include "SessionArrangementRecorder.h"
#include "SessionAudioRecorder.h"
#include "SessionFollow.h"
#include "SessionModel.h"
#include "SessionPlayback.h"
#include "lmms_export.h"

#ifdef LMMS_TESTING
class SessionSchedulerTest;
class SessionTransitionsTest;
#endif

namespace lmms
{

/*! Session View launch scheduler (task #595, SPEC-zene-studio A2/A3).
 *
 *  The engine is split in two halves that share nothing but a lock-free
 *  command queue:
 *
 *   - a *pure* half - `quantisationTicks()`, `resolveQuantisation()`,
 *     `launchTickAt()`, `applyLaunchCommand()` and `advanceLaunchState()`.
 *     No globals, no threads, no audio state: a test constructs a
 *     `SessionClockContext` and a `SlotLaunchState` and drives the whole
 *     decision exhaustively.
 *
 *   - the *engine* - `SessionScheduler` - which owns the launch state of every
 *     launched slot and consumes the queue from the audio thread.
 *
 *  THREADING. The launch state belongs to the audio thread. Nothing else ever
 *  reads or writes it. The model/GUI thread crosses over with `requestLaunch()`
 *  / `requestRelease()` / `requestStop()` / `reset()`, which do nothing but an
 *  atomic push (or an atomic increment) into fixed storage: no allocation, no
 *  lock, no syscall. The audio thread drains that queue in `processAudio()`.
 *  The command only says *what* was asked; *when* it takes effect is decided on
 *  the audio thread, from the audio thread's own clock - the GUI cannot know
 *  the sample-accurate transport position.
 *
 *  Quantisation is exactly the set the data layer already persists
 *  (SessionModel.h:70, `LaunchQuantisation`): None / 1 bar / 2 bars / 4 bars,
 *  plus Global which defers to the session default. That set is Live's, it is
 *  the one SPEC-zene-studio §4.1 names, and it is the one the versioned
 *  <session> block already round-trips - so the engine implements it rather
 *  than inventing a second vocabulary.
 */

// ---------------------------------------------------------------------------
// Pure launch decision
// ---------------------------------------------------------------------------

/*! Everything the pure decision needs to know about the clock. A caller reads
 *  these from the engine (see SessionScheduler::processAudio) or a test just
 *  fills them in. */
struct SessionClockContext
{
	//! The session clock's position right now, in ticks.
	tick_t positionTicks = 0;
	//! Ticks in one bar for the current time signature
	//! (Song::ticksPerBar() -> TimePos::ticksPerBar(), include/Song.h:132).
	tick_t ticksPerBar = 0;
	//! Frames in one tick (Engine::framesPerTick(), include/Engine.h:96).
	float framesPerTick = 0.0f;
	//! The song transport is running (as opposed to the session clock
	//! free-running on its own - SPEC A2's separate clock domain).
	bool transportRunning = false;
	//! The ticks the song transport has travelled across loop wraps so far
	//! (Song::m_loopDistance, accumulated by Song::enforceLoop at each wrap).
	//! Arrangement Record stamps its events with it, so a launch stopped in a
	//! later loop pass lands with the distance the transport really covered.
	std::int64_t loopDistance = 0;
};

/*! Length of one quantisation step in ticks; 0 for None, which means "no
 *  musical boundary - take effect as soon as the audio thread sees it".
 *  Global is not a length: it is resolved by resolveQuantisation() first, and
 *  is treated as 1 bar here so a caller that forgot cannot ask for a 0-tick
 *  grid by accident. */
tick_t quantisationTicks( LaunchQuantisation quantisation, tick_t ticksPerBar ) noexcept;

//! Resolves a per-clip quantisation against the session default (the only legal
//! meaning of LaunchQuantisation::Global).
LaunchQuantisation resolveQuantisation( LaunchQuantisation perClip,
	LaunchQuantisation sessionDefault ) noexcept;

/*! The tick at which a launch requested while the clock reads
 *  `ctx.positionTicks` takes effect: the next grid line *at or after* the
 *  request, so a request that lands exactly on a boundary fires at that
 *  boundary. Pure - the same inputs always give the same tick. */
tick_t launchTickAt( LaunchQuantisation quantisation, const SessionClockContext& ctx ) noexcept;

// ---------------------------------------------------------------------------
// Pure launch state machine
// ---------------------------------------------------------------------------

//! What the GUI/model thread asks for. Stop is mode-independent (an explicit
//! "stop this slot" from the UI or the API); Press/Release are the trigger. */
enum class LaunchCommandType : std::uint8_t
{
	Press = 0,
	Release,
	Stop,
	/*! Installs a Follow Action plan (or clears one, with `enabled` false) on a
	 *  cell. It touches no launch state: the plan is stored and the slot's own
	 *  state machine consults it while it plays (task #641). Same queue, same
	 *  producer, same POD rule as the three above. */
	Follow,
	//! Publishes what a cell HOLDS so a launched slot renders it (#597); POD.
	Content,
	//! R5.2: installs (or clears) a SCENE's chain - `scene` and `plan` are read.
	SceneFollow,
	//! R5.2: a scene row was launched - `scene` and `quantisation` are read.
	SceneLaunch,
	//! 0.5.0 L02 (WF-070): a playing slot continues from `position` ticks into its clip.
	Jump
};

//! Where a slot is in its launch life cycle.
enum class SlotPhase : std::uint8_t
{
	Idle = 0,     //!< nothing scheduled, nothing playing
	LaunchPending,//!< a start is scheduled for pendingTick
	Playing,      //!< started, not (yet) stopping
	StopPending   //!< a stop is scheduled for pendingTick
};

//! What the clock has reached, returned by advanceLaunchState().
enum class LaunchEvent : std::uint8_t
{
	None = 0,
	Started,     //!< playback begins at pendingTick (or a Trigger re-launch)
	Retriggered, //!< Repeat: the clip started over at a grid line while held
	Stopped      //!< playback ends at pendingTick
};

/*! The launch state of one slot. Owned by the audio thread; trivially
 *  copyable so it can live in fixed storage. */
struct SlotLaunchState
{
	SlotPhase phase = SlotPhase::Idle;
	//! Tick the pending transition fires at (LaunchPending / StopPending).
	tick_t pendingTick = 0;
	//! Tick playback last started at (Repeat retriggers from here).
	tick_t startedTick = 0;
	//! Grid step in ticks captured when the launch was requested; 0 means the
	//! slot was launched with None quantisation (no grid to retrigger on).
	tick_t retriggerTicks = 0;
	//! How many times playback has started (Started + Retriggered events).
	std::uint32_t startCount = 0;
	//! Gate/Repeat: the trigger is still held.
	bool held = false;
};

/*! Applies one command to a slot's state. Pure; `state` is the only thing it
 *  touches. `quantisation` must already be resolved (never Global). */
void applyLaunchCommand( SlotLaunchState& state, LaunchMode mode,
	LaunchQuantisation quantisation, LaunchCommandType command,
	const SessionClockContext& ctx ) noexcept;

/*! Fires whatever `ctx` has reached and advances `state` accordingly. Pure.
 *  Call once per audio period, before using the resulting phase. */
LaunchEvent advanceLaunchState( SlotLaunchState& state, LaunchMode mode,
	const SessionClockContext& ctx ) noexcept;

// ---------------------------------------------------------------------------
// The engine
// ---------------------------------------------------------------------------

//! Grid line of a lastStartLine() value (the tick the start events were
//! scheduled on, i.e. SlotLaunchState::startedTick - not the audio period that
//! noticed them).
inline tick_t startLineTick( std::uint64_t packed ) noexcept
{
	return static_cast<tick_t>( packed >> 32 );
}

//! Start events that fired on that one grid line.
inline std::uint32_t startLineStarts( std::uint64_t packed ) noexcept
{
	return static_cast<std::uint32_t>( packed & 0xffffffffULL );
}

//! Packs (grid line, start count) the way lastStartLine() reports them.
inline std::uint64_t packStartLine( tick_t line, std::uint32_t starts ) noexcept
{
	return ( static_cast<std::uint64_t>( static_cast<std::uint32_t>( line ) ) << 32 ) | starts;
}

/*! Owns the launch state of the launched slots and the lock-free command
 *  queue. See the file comment for the threading contract. */
class LMMS_EXPORT SessionScheduler
{
public:
	//! Concurrently launched slots. A press with no free entry is dropped and
	//! counted (droppedCommands()) rather than allocating.
	static constexpr std::size_t MaxActiveSlots = 64;
	//! Commands that can be in flight model thread -> audio thread.
	static constexpr std::size_t CommandQueueCapacity = 256;

	SessionScheduler() = default;
	SessionScheduler( const SessionScheduler& ) = delete;
	SessionScheduler& operator=( const SessionScheduler& ) = delete;

	// ---- model/GUI thread ---------------------------------------------

	/*! Queues a trigger press. Returns false when the queue is full (the
	 *  request is dropped; nothing is allocated either way). */
	bool requestLaunch( int track, int scene, LaunchMode mode,
		LaunchQuantisation quantisation ) noexcept;
	//! Queues a trigger release (Gate/Repeat; ignored by Trigger/Toggle).
	bool requestRelease( int track, int scene, LaunchMode mode,
		LaunchQuantisation quantisation ) noexcept;
	//! Queues an explicit stop, in the slot's own mode.
	bool requestStop( int track, int scene, LaunchMode mode,
		LaunchQuantisation quantisation ) noexcept;
	//! 0.5.0 L02 (WF-070): queues a jump - the playing slot continues from @a position ticks into its clip.
	bool requestJump( int track, int scene, tick_t position ) noexcept;

	/*! Drops every launched slot on the audio thread's next period. Used when
	 *  the project changes under the engine. Lock-free and allocation-free:
	 *  it is one atomic increment, so it is safe from anywhere. */
	void reset() noexcept;

	//! Enables/disables EVERY chain at once (Live's global toggle); engine state, not project state.
	void setFollowActionsEnabled( bool enabled ) noexcept;
	bool followActionsEnabled() const noexcept;

	//! Publishes what a cell holds so a launched slot renders it (#597); one queue push. @a startTicks
	//! (WF-060): where in its clip the cell starts playing. @a clip (WF-055): an audio cell's clip.
	bool publishSlotContent( int track, int scene, int patternId, tick_t loopLengthTicks,
		bool legato = false, tick_t startTicks = 0, const SampleBuffer* clip = nullptr, const SessionAudioShape& audio = {} ) noexcept;

	//! One cell the audio thread refused to install because the content table
	//! was full (3537). patternId is what the cell tried to publish
	//! (-1 for an audio cell, whose clip pointer is not carried here).
	struct RefusedContentCell
	{
		int track = -1;
		int scene = -1;
		int patternId = -1;
	};
	//! The cells whose content was queued but never installed because the
	//! fixed content table was full, in slot-index order (NOT refusal order:
	//! a refusal takes the first empty slot, so a cell that installs and a
	//! later refusal can reuse its slot). At most MaxRefusedContentCells are
	//! listed: past that the audio thread evicts the cell it has refused
	//! longest ago, so a flood keeps the newest cells and the rest are visible
	//! only through droppedCommands(). A cell that later installs (an entry was
	//! freed) is no longer listed. Model thread; builds a short list from the
	//! audio thread's fixed slots - the one snapshot a caller needs to name the
	//! unpublished cells, which droppedCommands() alone cannot do. Cells whose
	//! track is outside 0..32767 or scene outside 0..65535 cannot be packed and
	//! are counted but not listed (the grid clamps at 256 tracks x 512 scenes).
	QList<RefusedContentCell> refusedContentCells() const noexcept;
	//! Number of refused-cell slots; fixed, so the audio thread never
	//! allocates recording a refusal.
	static constexpr std::size_t MaxRefusedContentCells = 128;

	//! What this column should render this period (#597). Audio thread.
	SessionSlotPlayback playbackForColumn( int track ) const noexcept;

	//! Q050-489: commands that can still be queued now - a lower bound, the audio thread only frees more. Model thread.
	std::size_t commandQueueSpace() const noexcept { return m_queue.space(); }
	//! Commands refused because the queue was full, or because a fixed table
	//! had no free entry (a press, a Follow plan, a scene plan, or a content
	//! cell - see refusedContentCells()). Any thread.
	std::uint64_t droppedCommands() const noexcept
	{
		return m_dropped.load( std::memory_order_relaxed );
	}

	// ---- audio thread --------------------------------------------------

	/*! Advances the session clock, drains the command queue and fires any
	 *  launch the clock has reached. Allocation-free and lock-free: the whole
	 *  path is a bounded loop over fixed storage
	 *  (see SessionSchedulerTest::audioThreadPathDoesNotAllocate).
	 *
	 *  `snapshot` carries the song's view of the clock for this period;
	 *  `framesThisPeriod` is how far the session clock advances when the song
	 *  transport is not running. */
	void processAudio( const SessionClockContext& snapshot,
		f_cnt_t framesThisPeriod ) noexcept;

	/*! True while a slot on this track column is Playing - the track's session
	 *  content has taken it over, so its arrangement content must not play
	 *  (SPEC-zene-studio A1 mutual exclusivity). Audio thread. */
	bool trackIsSessionActive( int track ) const noexcept;

	/*! Phase of the slot at (track, scene), Idle when it has never launched or
	 *  has finished. Audio thread. */
	SlotPhase slotPhase( int track, int scene ) const noexcept;

	//! Slots currently holding state. Audio thread.
	int activeSlotCount() const noexcept;

	//! Starts since the last reset() (Started + Retriggered). Any thread.
	std::uint64_t completedLaunches() const noexcept
	{
		return m_launches.load( std::memory_order_relaxed );
	}

	/*! Commands the audio thread has consumed since the last reset(). Relaxed
	 *  and allocation-free; it exists so the cross-thread hand-off can be
	 *  checked for loss without a debugger. Any thread. */
	std::uint64_t processedCommands() const noexcept
	{
		return m_processed.load( std::memory_order_relaxed );
	}

	/*! The most recent start events, packed as ONE value so a reader can never
	 *  see a grid line and a count from different events: see packStartLine()
	 *  / startLineTick() / startLineStarts(). `startLineStarts() == 4` after
	 *  four clips were launched at one bar line is the session-launch sync
	 *  proof - four starts on ONE grid line, reported without reading the
	 *  audio thread's slot table from the model thread.
	 *
	 *  A later start on a different line REPLACES the pair with a count of 1,
	 *  so the value always describes the newest line only. Any thread; relaxed,
	 *  because it is a diagnostic and never a synchronisation primitive. */
	std::uint64_t lastStartLine() const noexcept
	{
		return m_lastStartLine.load( std::memory_order_relaxed );
	}

	/*! The audio thread's clock when it noticed the most recent start event.
	 *  The distance from startLineTick(lastStartLine()) is the audio period the
	 *  event was noticed in - it is what makes the grid line a measurement
	 *  rather than a restatement of the request. Any thread. */
	tick_t lastStartObservedTick() const noexcept
	{
		return m_lastStartObservedTick.load( std::memory_order_relaxed );
	}

	//! The session clock's tick position after the last processAudio(). Audio
	//! thread.
	tick_t positionTicks() const noexcept { return m_positionTicks; }

	// ---- Follow Actions and Arrangement Record (task #641, SPEC §4.1) ---

	/*! Installs a cell's Follow Action plan, or clears it when
	 *  `plan.enabled` is false. Model thread; one queue push, no allocation.
	 *  False when the queue is full (dropped, counted), like the launches.
	 *
	 *  The accessors below are the model thread's WHOLE view of the engine's
	 *  Follow Action state, because the installed plans are audio-thread
	 *  storage: the armed cells as a count and as a bitmask (bit
	 *  `track * 8 + scene`, for track < 8 and scene < 8 - the count cannot
	 *  answer WHICH cell), the fires since the last reset(), and the newest fire
	 *  packed as ONE 64-bit word, so a reader can never pair a new outcome with
	 *  the previous tick. Their bodies are in src/core/SessionFollow.cpp with
	 *  the rest of the feature, so this header stays inside the ratchet. */
	bool requestFollowPlan( int track, int scene, const FollowPlan& plan ) noexcept;
	int armedFollowCells() const noexcept;
	std::uint64_t armedFollowCellsMask() const noexcept;
	std::uint64_t followFires() const noexcept;
	std::uint64_t lastFollowFire() const noexcept;

	// ---- Scene Follow Actions (R5.2; bodies in src/core/SessionSceneFollow.cpp) ----

	/*! Installs a SCENE's chain, or clears it with `plan.enabled` false. Model thread;
	 *  one queue push, no allocation. The chain runs while the scene is the launched row:
	 *  at its action time it moves every column playing that row together - Stop stops
	 *  them, PlayAgain restarts them, the scene-addressing actions move them to the target
	 *  row - and while it runs it takes precedence over the chains of the row's cells. */
	bool requestSceneFollowPlan( int scene, const FollowPlan& plan ) noexcept;
	/*! Marks @a scene as the launched row from the grid line @a quantisation resolves to
	 *  (the line its cells' presses resolve to). Model thread; session.launch_scene calls it. */
	bool requestSceneLaunch( int scene, LaunchQuantisation quantisation ) noexcept;
	//! The row whose chain is running, or -1. Any thread; relaxed.
	int activeScene() const noexcept;
	//! Scenes with an enabled chain installed. Any thread; relaxed.
	int armedFollowScenes() const noexcept;
	//! Fires of SCENE chains since the last reset() (followFires() counts them too).
	std::uint64_t sceneFollowFires() const noexcept;

	/*! R5.3: what column @a track is doing, as the audio thread last published it - the
	 *  clip-launch grid's reading. Covers the Session View's 256 supported tracks. Any thread.
	 *  @c phase / @c scene describe the clip sounding on the column (Playing or StopPending)
	 *  when there is one, otherwise the pending launch (new-p8-220). */
	static constexpr int PublishedColumns = 256;
	struct ColumnState
	{
		SlotPhase phase = SlotPhase::Idle;
		int scene = -1;
		//! a launch queued behind the clip sounding on the column (LaunchPending while
		//! @c phase is Playing or StopPending); -1 when none
		int queuedScene = -1;
	};
	ColumnState columnState( int track ) const noexcept;

	//! Arrangement Record's event ring (task #641): the model thread consumes it
	//! (ControlCommandsSessionRecord.cpp); the audio thread feeds it while armed.
	SessionArrangementRecorder& arrangementRecorder() noexcept;

	//! 0.5.0 L02 (WF-055): the audio take a launcher cell is recording, fed from the launch events
	//! below and from the period's input (Song::processNextBuffer). include/SessionAudioRecorder.h.
	SessionAudioRecorder& audioRecorder() noexcept { return m_audioRecorder; }
	const SessionAudioRecorder& audioRecorder() const noexcept { return m_audioRecorder; }
	const SessionArrangementRecorder& arrangementRecorder() const noexcept;

private:
#ifdef LMMS_TESTING
	friend class ::SessionSchedulerTest;
	friend class ::SessionTransitionsTest;  // Q050-489: drives drainCommands with a reset between two periods' steps
#endif

	struct Command
	{
		int track = 0;
		int scene = 0;
		LaunchCommandType type = LaunchCommandType::Press;
		LaunchMode mode = LaunchMode::Trigger;
		LaunchQuantisation quantisation = LaunchQuantisation::Bar;
		//! Only read for LaunchCommandType::Follow; a POD payload, so the queue
		//! stays a fixed array of trivially copyable elements.
		FollowPlan plan;
		//! Only read for Content (#597). POD, like `plan`.
		SessionSlotContent content;
		//! Only read for Jump (WF-070): ticks into the clip.
		tick_t position = 0;
		//! Q050-489: the reset generation it was queued in; one queued before a reset is dropped with what it reset.
		std::uint32_t generation = 0;
	};

	/*! Fixed-capacity single-producer/single-consumer queue. The model thread
	 *  only touches m_write and m_data[]; the audio thread only m_read and
	 *  m_data[]. Indices are published with release stores and observed with
	 *  acquire loads - the same invariant class as the in-tree WASM ring
	 *  (src/wasm/WasmSpscRingBuffer.h). */
	class CommandQueue
	{
	public:
		bool push( const Command& command ) noexcept
		{
			const std::size_t write = m_write.load( std::memory_order_relaxed );
			const std::size_t next = ( write + 1 ) % storageSize;
			if( next == m_read.load( std::memory_order_acquire ) )
			{
				return false;
			}
			m_data[write] = command;
			m_write.store( next, std::memory_order_release );
			return true;
		}

		//! Entries a push can still take. Producer side: the consumer only ever frees more.
		std::size_t space() const noexcept
		{
			const std::size_t used = ( m_write.load( std::memory_order_relaxed ) + storageSize
				- m_read.load( std::memory_order_acquire ) ) % storageSize;
			return CommandQueueCapacity - used;
		}
		bool pop( Command& command ) noexcept
		{
			const std::size_t read = m_read.load( std::memory_order_relaxed );
			if( read == m_write.load( std::memory_order_acquire ) )
			{
				return false;
			}
			command = m_data[read];
			m_read.store( ( read + 1 ) % storageSize, std::memory_order_release );
			return true;
		}

	private:
		static constexpr std::size_t storageSize = CommandQueueCapacity + 1;
		std::array<Command, storageSize> m_data{};
		std::atomic<std::size_t> m_read{ 0 };
		std::atomic<std::size_t> m_write{ 0 };
	};

	struct ActiveSlot
	{
		int track = -1;
		int scene = -1;
		LaunchMode mode = LaunchMode::Trigger;
		LaunchQuantisation quantisation = LaunchQuantisation::Bar;
		SlotLaunchState state;
		//! Follow Actions: the action time this slot waits for, and whether it
		//! has been initialised for the playback running now. Audio thread.
		bool followScheduled = false;
		//! Wide on purpose: a deadline past tick_t's range stays unreachable
		//! instead of wrapping negative (followDeadlineTick, SessionFollow.h).
		std::int64_t followNextTick = 0;
		//! E1: the tick this playback's phase counts from, valid for the start at
		//! phaseOriginFor - a legato launch inherits the outgoing clip's origin; any
		//! other start (or a start this was not set for) counts from startedTick.
		tick_t phaseOrigin = 0;
		tick_t phaseOriginFor = -1;
	};

	/*! One installed plan. A separate fixed table rather than a member of
	 *  ActiveSlot, because a plan outlives the playback it was installed for and
	 *  a cell that has never launched has no ActiveSlot to hang it on. */
	struct InstalledFollowPlan
	{
		int track = -1;
		int scene = -1;
		FollowPlan plan;
	};

	bool enqueue( const Command& command ) noexcept;
	ActiveSlot* findSlot( int track, int scene ) noexcept;
	ActiveSlot* claimSlot( int track, int scene ) noexcept;
	//! Applies at most `budget` queued commands, in order; the rest stay queued for the next period.
	void drainCommands( const SessionClockContext& snapshot, SessionClockContext& ctx, std::size_t budget ) noexcept;
	//! The same drain on a period whose clock is @a ctx alone (no reset can move it): the budget's own tests.
	void drainCommands( const SessionClockContext& ctx, std::size_t budget ) noexcept
	{
		SessionClockContext period = ctx;
		drainCommands( ctx, period, budget );
	}
	//! Applies one dequeued command. Audio thread; the body of drainCommands' loop.
	void applyCommand( const Command& command, const SessionClockContext& ctx ) noexcept;
	//! Audio thread: applies one published cell's content (#597); body in SessionPlayback.cpp.
	bool applySlotContent( const SessionSlotContent& content ) noexcept;
	//! Audio thread: records (or clears) one refused content cell in the fixed
	//! slots; bounded, no allocation. Bodies in SessionPlayback.cpp.
	void noteRefusedContentCell( const SessionSlotContent& content ) noexcept;
	void noteContentInstalled( const SessionSlotContent& content ) noexcept;
	//! Audio thread: clears the refused-cell slots (a project change, beside
	//! m_slotContent.clear()); body in SessionPlayback.cpp.
	void clearRefusedContentCells() noexcept;
	//! Publishes one start event for the model thread. Audio thread; body in SessionFollow.cpp.
	void publishStart( tick_t line, tick_t observed ) noexcept;
	//! Applies a pending reset() request. True when everything was dropped.
	bool consumeResetRequest() noexcept;
	//! Moves the session clock for this period (SPEC A2's separate domain).
	void advanceClock( const SessionClockContext& snapshot, f_cnt_t framesThisPeriod ) noexcept;
	//! Fires whatever the clock has reached, one pass over the active slots.
	void advanceSlots( const SessionClockContext& ctx ) noexcept;

	// ---- Follow Actions, audio thread (bodies in SessionFollow.cpp) -----
	//! Stores (or clears) one cell's plan; false when the fixed table is full.
	bool installFollowPlan( int track, int scene, const FollowPlan& plan ) noexcept;
	//! The plan installed for a cell, or nullptr. Audio thread.
	const FollowPlan* planFor( int track, int scene ) const noexcept;
	/*! Evaluates one playing slot's chain against the clock, firing at most one
	 *  action per action time. Audio thread; the rules are in SessionFollow.h. */
	void evaluateFollow( ActiveSlot& slot, const SessionClockContext& ctx ) noexcept;
	//! evaluateFollow's SwitchScene arm: moves the column to the fire's target cell, or
	//! stops it there when that cell is empty. Audio thread; body in SessionFollow.cpp.
	void applyCellFollowSwitch( ActiveSlot& slot, const FollowFire& fire, tick_t firedAt,
		const FollowPlan& plan, const SessionClockContext& ctx ) noexcept;
	//! evaluateFollow's clock: schedules the first action time one @a step after the start,
	//! then reports whether @a positionTicks has reached the scheduled one.
	static bool followActionDue( ActiveSlot& slot, tick_t step, tick_t positionTicks ) noexcept;
	/*! Everything the launch state machine's events imply for this task: the launch
	 *  counters and the start-line publication, the slot's schedule, and the Arrangement
	 *  Record's ring. One place, so they cannot disagree about what happened here. */
	//! E1: the phase origin a just-started slot plays from (legato inheritance).
	tick_t legatoOriginFor( const ActiveSlot& slot ) const noexcept;
	//! A started clip stops every other clip playing on its column.
	void takeColumnOver( const ActiveSlot& slot ) noexcept;
	void afterLaunchEvents( ActiveSlot& slot, const SessionClockContext& ctx,
		LaunchEvent event ) noexcept;
	//! Records the launched cell's immutable content identity with Arrangement Record.
	void recordArrangementStart( int track, int scene, tick_t tick ) noexcept;
	//! Publishes a fire for the model thread. Audio thread; body in SessionFollow.cpp.
	void publishFollowFire( const FollowFire& fire, tick_t tick ) noexcept;
	//! Audio thread: how many installed cells have an ENABLED plan.
	void recountArmedFollowCells() noexcept;

	// ---- Scene Follow Actions, audio thread (bodies in SessionSceneFollow.cpp) ----
	struct InstalledScenePlan
	{
		int scene = -1;
		FollowPlan plan;
	};
	bool installScenePlan( int scene, const FollowPlan& plan ) noexcept;
	//! The scene's table entry, or (with @a claimFree) a free one; nullptr when neither.
	InstalledScenePlan* sceneEntry( int scene, bool claimFree ) noexcept;
	const FollowPlan* dueScenePlan( const SessionClockContext& ctx ) noexcept;
	bool rowPlaying( int scene ) const noexcept;
	//! Drains a SceneFollow or SceneLaunch command; false for any other type.
	bool applySceneCommand( const Command& command, const SessionClockContext& ctx ) noexcept;
	//! WF-070: apply a Jump command; false for any other command.
	bool applyJump( const Command& command ) noexcept;
	//! A playing cell's own enabled plan, unless its launched row's chain governs it.
	const FollowPlan* cellPlanFor( const ActiveSlot& slot ) const noexcept;
	const FollowPlan* scenePlanFor( int scene ) const noexcept;
	//! The launched row's chain governs @a slot: the cell's own chain is skipped.
	bool sceneOverrides( const ActiveSlot& slot ) const noexcept;
	void startScene( int scene, tick_t startTick ) noexcept;
	//! Once per period after the slots: the launched row's chain, if it has one.
	void evaluateSceneFollow( const SessionClockContext& ctx ) noexcept;
	//! Applies a fired scene action to every column playing the launched row.
	void applySceneFire( const FollowFire& fire, tick_t firedAt, const SessionClockContext& ctx ) noexcept;
	//! Whether a follow switch may move @a slot to @a targetScene: the cell holds published
	//! content, or the switch only restarts the cell the slot already plays. Audio thread.
	bool switchTargetHasContent( const ActiveSlot& slot, int targetScene ) const noexcept;
	//! Applies one fired scene action to one slot; true when a start is published for it.
	bool applySceneFireToSlot( ActiveSlot& slot, const FollowFire& fire, tick_t firedAt ) noexcept;
	void resetSceneFollow() noexcept;
	//! Audio thread, once per period: each column's phase and scene, packed per column.
	void publishColumns() noexcept;
	//! Low 32 bits = the column word, high 32 bits = the queued launch word; one store, so a
	//! reader never sees half of a period.
	std::array<std::atomic<std::uint64_t>, PublishedColumns> m_columnStates{};

	//! The refused-cell slots the model thread reads (3537): written only by
	//! the audio thread (applyCommand's Content branch). One slot is ONE atomic
	//! word - valid(1) | track(15) | scene(16) | pattern(32), bit 63 down - so
	//! a reader gets a consistent cell from a single acquire load and (0,0) is
	//! representable (0 means empty). The model thread scans every slot; there
	//! is no shared count.
	std::array<std::atomic<std::uint64_t>, MaxRefusedContentCells> m_refusedContent{};
	//! Audio-thread-only bookkeeping, parallel to m_refusedContent: when each
	//! slot was last refused (a newer refusal has a larger stamp), used to
	//! evict the stalest cell when every slot is taken. A 32-bit stamp wraps
	//! after 2^32 refusals; the eviction order is then wrong for one lap, which
	//! only decides WHICH cell of an overflowing flood is listed.
	std::array<std::uint32_t, MaxRefusedContentCells> m_refusedStamp{};
	std::uint32_t m_refusedClock = 0;

	std::array<InstalledScenePlan, MaxFollowPlans> m_scenePlans{};
	int m_activeScene = -1;
	tick_t m_sceneStartTick = 0;
	bool m_sceneFollowScheduled = false;
	//! Wide for the cell deadline's reason: past-range stays unreachable.
	std::int64_t m_sceneFollowNext = 0;
	std::atomic<int> m_activeSceneReading{ -1 };
	std::atomic<int> m_armedScenes{ 0 };
	std::atomic<std::uint64_t> m_sceneFollowFires{ 0 };

	std::array<ActiveSlot, MaxActiveSlots> m_active{};
	std::array<InstalledFollowPlan, MaxFollowPlans> m_followPlans{};
	//! What each cell holds, published through the queue (#597); capacity and
	//! its refusal rule are in SessionPlayback.h.
	SessionSlotContentTable m_slotContent{};
	CommandQueue m_queue;
	std::atomic<std::uint64_t> m_dropped{ 0 };
	std::atomic<std::uint64_t> m_launches{ 0 };
	std::atomic<std::uint64_t> m_processed{ 0 };
	//! Packed (grid line, start count) of the newest start events; see
	//! lastStartLine(). Model-thread readable, so it is a plain relaxed atomic
	//! rather than a member of the audio thread's slot table.
	std::atomic<std::uint64_t> m_lastStartLine{ 0 };
	//! The audio clock when that event was noticed; see lastStartObservedTick().
	std::atomic<tick_t> m_lastStartObservedTick{ 0 };
	//! Project-change generation; bumping it makes the audio thread drop every
	//! active slot on its next period (see reset()).
	std::atomic<std::uint32_t> m_resetGeneration{ 0 };
	std::atomic<bool> m_followEnabled{ true };  //!< the global Follow Actions toggle.
	std::uint32_t m_seenGeneration = 0;

	// ---- Follow Actions and Arrangement Record (task #641) --------------
	//! Newest fire, packed; see lastFollowFire().
	std::atomic<std::uint64_t> m_lastFollowFire{ 0 };
	std::atomic<std::uint64_t> m_followFires{ 0 };
	//! Cells with an enabled plan installed; see armedFollowCells().
	std::atomic<int> m_followArmed{ 0 };
	//! The same set as a bitmask, bit (track * 8 + scene); same store as the
	//! count. See armedFollowCellsMask().
	std::atomic<std::uint64_t> m_followArmedMask{ 0 };
	//! The audio thread's Follow Action RNG (xorshift32); needs no atomic.
	std::uint32_t m_followRng = 0x2545f491u;
	//! Arrangement Record's ring: fed by the audio thread, drained by the model
	//! thread (include/SessionArrangementRecorder.h).
	SessionArrangementRecorder m_recorder;
	//! WF-055: the cell's audio take (include/SessionAudioRecorder.h).
	SessionAudioRecorder m_audioRecorder;

	// ---- audio-thread-only session clock (SPEC A2) ---------------------
	tick_t m_positionTicks = 0;
	double m_freeRunFrames = 0.0;
	bool m_wasRunning = false;
};

} // namespace lmms

#endif // LMMS_SESSION_SCHEDULER_H
