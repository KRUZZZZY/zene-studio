/*
 * SessionPlayback.cpp - the published content of session cells, and the view the
 * render path reads (board card #597).
 *
 * WHY SessionScheduler MEMBERS ARE DEFINED IN THIS FILE. Both SessionScheduler.h
 * and SessionScheduler.cpp are held against the whole-tree file-length ratchet
 * (500 lines; the header is AT it and the .cpp is within 9 lines of it), which is
 * the same reason the Follow Actions bodies live in SessionFollow.cpp. The new
 * bodies therefore live here, in the translation unit that owns the feature, and
 * the header carries only the declarations. Member definitions are not required
 * to sit beside their class - see include/SessionScheduler.h's own note about it.
 */
#include "SessionPlayback.h"

#include <algorithm>
#include <limits>

#include "Engine.h"
#include "SessionAudioCells.h"
#include "SessionScheduler.h"
#include "Song.h"

namespace lmms
{

namespace
{

bool hasCurrentPlaybackTake( const SlotLaunchState& state ) noexcept
{
	return state.phase == SlotPhase::Playing
		|| state.phase == SlotPhase::StopPending
		|| ( state.phase == SlotPhase::LaunchPending && state.startCount > 0 );
}

} // namespace


bool SessionSlotContentTable::install( int track, int scene, int patternId,
	tick_t loopLengthTicks, bool legato, tick_t startTicks, const SampleBuffer* clip, const SessionAudioShape& audio ) noexcept
{
	// A cell has something to render when it holds a pattern OR an audio clip (WF-055: an
	// audio cell publishes patternId -1 with its clip, so patternId alone cannot tell an
	// audio cell from an empty one).
	const bool hasContent = patternId >= 0 || clip != nullptr;
	// Replace in place when the cell is already known: re-publishing a cell is
	// the ordinary case (the model edits a slot), and it must not consume a
	// second entry.
	for( std::size_t i = 0; i < m_count; ++i )
	{
		if( m_entries[i].track == track && m_entries[i].scene == scene )
		{
			if( !hasContent )
			{
				// A cell that LOSES its content gives its entry back: the last
				// entry moves into the hole and the count drops. A bounded move
				// over fixed storage, so the audio thread neither allocates nor
				// locks, and a churn of real -> empty cells cannot fill the table.
				m_entries[i] = m_entries[m_count - 1];
				m_entries[m_count - 1] = SessionSlotContent{};
				--m_count;
				return true;
			}
			m_entries[i].patternId = patternId;
			m_entries[i].loopLengthTicks = loopLengthTicks;
			m_entries[i].legato = legato;
			m_entries[i].startTicks = startTicks;
			m_entries[i].clip = clip;
			m_entries[i].audio = audio;
			return true;
		}
	}
	// A cell with NOTHING to render takes no entry: an absent entry already means
	// patternId < 0 to every reader (find() returning nullptr is the pre-#597
	// "nothing to render" the render path handles). The model publishes EVERY
	// cell of the grid, empty ones included, so claiming an entry for each one
	// filled the fixed table with cells that render nothing - and the MIDI cell
	// added to a grid one column wider was refused and played silently.
	if( !hasContent )
	{
		return true;
	}
	if( m_count >= Capacity )
	{
		return false;
	}
	m_entries[m_count].track = track;
	m_entries[m_count].scene = scene;
	m_entries[m_count].patternId = patternId;
	m_entries[m_count].loopLengthTicks = loopLengthTicks;
	m_entries[m_count].legato = legato;
	m_entries[m_count].startTicks = startTicks;
	m_entries[m_count].clip = clip;
	m_entries[m_count].audio = audio;
	++m_count;
	return true;
}


const SessionSlotContent* SessionSlotContentTable::find( int track, int scene ) const noexcept
{
	for( std::size_t i = 0; i < m_count; ++i )
	{
		if( m_entries[i].track == track && m_entries[i].scene == scene )
		{
			return &m_entries[i];
		}
	}
	return nullptr;
}


void SessionSlotContentTable::clear() noexcept
{
	for( std::size_t i = 0; i < m_count; ++i )
	{
		m_entries[i] = SessionSlotContent{};
	}
	m_count = 0;
}


bool SessionScheduler::publishSlotContent( int track, int scene, int patternId,
	tick_t loopLengthTicks, bool legato, tick_t startTicks, const SampleBuffer* clip, const SessionAudioShape& audio ) noexcept
{
	// One queue push, exactly like requestLaunch/installFollowPlan: no
	// allocation, no lock, no syscall. The audio thread applies it into the
	// fixed table, so a cell's content is never read from model-thread storage.
	Command command;
	command.track = track;
	command.scene = scene;
	command.type = LaunchCommandType::Content;
	command.content = SessionSlotContent{ track, scene, patternId, loopLengthTicks, legato, startTicks, clip, audio };
	return enqueue( command );
}


bool SessionScheduler::applySlotContent( const SessionSlotContent& content ) noexcept
{
	// Audio thread, from drainCommands(). A bounded walk over fixed storage; a
	// full table refuses rather than growing (the capacity and the consequence
	// are stated in include/SessionPlayback.h). A refused cell keeps the
	// pre-#597 behaviour for that slot: it takes its column over and renders
	// nothing, which is observable rather than a crash or a clamp.
	return m_slotContent.install( content.track, content.scene, content.patternId,
		content.loopLengthTicks, content.legato, content.startTicks, content.clip, content.audio );
}


namespace
{

// One refused cell in two words (3537): track|scene as ONE plain word in
// RefusedSlot::address (written only by the audio thread - the m_columnStates
// precedent, SessionSceneFollow.cpp), patternId in RefusedSlot::pattern.
// The model thread brackets its read of the pair (seqlock-lite): the writer
// stores the pattern first, then the address, so a reader whose bracket
// changes retries instead of pairing one cell's coordinates with another's
// pattern. Zero address is empty. The grid clamps tracks at 512 and scenes
// at 512 and a pattern id is a PatternStore index, so every field fits.


std::uint32_t packRefusedAddress( int track, int scene ) noexcept
{
	return ( static_cast<std::uint32_t>( track ) << 16 ) | static_cast<std::uint32_t>( scene );
}


bool unpackRefusedAddress( std::uint32_t packed, int& track, int& scene ) noexcept
{
	if( packed == 0 )
	{
		return false;
	}
	track = static_cast<int>( packed >> 16 );
	scene = static_cast<int>( packed & 0xffffu );
	return true;
}

} // namespace


void SessionScheduler::noteRefusedContentCell( const SessionSlotContent& content ) noexcept
{
	// Audio thread, from applyCommand's Content branch (3537). Bounded stores
	// into fixed ring storage: no allocation, no lock, no log. A cell refused
	// twice keeps its newest pattern; re-recording it in place cannot fill
	// the ring with duplicates of one cell.
	const std::uint32_t address = packRefusedAddress( content.track, content.scene );
	for( std::size_t i = 0; i < m_refusedCount; ++i )
	{
		if( m_refusedContent[i].address == address )
		{
			m_refusedContent[i].pattern.store(
				static_cast<std::uint32_t>( content.patternId ), std::memory_order_relaxed );
			return;
		}
	}
	RefusedSlot& slot = m_refusedContent[m_refusedNext];
	slot.pattern.store( static_cast<std::uint32_t>( content.patternId ), std::memory_order_relaxed );
	slot.address = address;
	m_refusedNext = ( m_refusedNext + 1 ) % MaxRefusedContentCells;
	if( m_refusedCount < MaxRefusedContentCells )
	{
		++m_refusedCount;
	}
}


void SessionScheduler::noteContentInstalled( const SessionSlotContent& content ) noexcept
{
	// Audio thread (3537): a successful install - a first entry, a replacement,
	// or an empty publish that takes no entry - means the cell is published
	// now, so any refusal recorded for it is stale. Removal swaps the newest
	// ring slot into the hole (the content table's own give-back shape).
	const std::uint32_t address = packRefusedAddress( content.track, content.scene );
	for( std::size_t i = 0; i < m_refusedCount; ++i )
	{
		if( m_refusedContent[i].address == address )
		{
			--m_refusedCount;
			RefusedSlot& hole = m_refusedContent[i];
			const RefusedSlot& last = m_refusedContent[m_refusedCount];
			hole.pattern.store( last.pattern.load( std::memory_order_relaxed ), std::memory_order_relaxed );
			hole.address = last.address;
			if( m_refusedNext > m_refusedCount )
			{
				m_refusedNext = m_refusedCount;
			}
			return;
		}
	}
}


void SessionScheduler::clearRefusedContentCells() noexcept
{
	// Audio thread (3537), beside m_slotContent.clear() in consumeResetRequest:
	// a project change starts a fresh grid, so last project's refusals must
	// not name cells of the next one.
	for( auto& slot : m_refusedContent )
	{
		slot.address = 0;
		slot.pattern.store( 0, std::memory_order_relaxed );
	}
	m_refusedCount = 0;
	m_refusedNext = 0;
}


QList<SessionScheduler::RefusedContentCell> SessionScheduler::refusedContentCells() const noexcept
{
	// Model thread (3537): one snapshot of the audio thread's fixed ring.
	// Each slot's address is read twice around its pattern (seqlock-lite):
	// the writer stores the pattern first, then the address, so equal
	// brackets mean no write landed in between - or the slot was rewritten
	// with the identical cell, which is indistinguishable and equally true.
	// A mismatch retries rather than pairing one cell's coordinates with
	// another's pattern. The ring bookkeeping (count/next) is audio-thread
	// owned; a concurrent reset can at most shorten the snapshot.
	QList<RefusedContentCell> refused;
	const std::size_t count = m_refusedCount;
	for( std::size_t i = 0; i < count; ++i )
	{
		const RefusedSlot& slot = m_refusedContent[i];
		const std::uint32_t before = slot.address;
		if( before == 0 )
		{
			continue;
		}
		const std::uint32_t pattern = slot.pattern.load( std::memory_order_relaxed );
		if( slot.address != before )
		{
			continue; // rewritten under us: skip rather than name it wrong
		}
		int track = -1;
		int scene = -1;
		if( !unpackRefusedAddress( before, track, scene ) )
		{
			continue;
		}
		RefusedContentCell entry;
		entry.track = track;
		entry.scene = scene;
		entry.patternId = static_cast<int>( pattern );
		refused.append( entry );
	}
	return refused;
}


SessionSlotPlayback SessionScheduler::playbackForColumn( int track ) const noexcept
{
	SessionSlotPlayback view;
	for( const auto& slot : m_active )
	{
		if( slot.track != track )
		{
			continue;
		}
		// StopPending counts as playing: the clip has not stopped yet. A pending
		// retrigger also keeps rendering the last started take until its grid
		// line. These are the same active-state rules as trackIsSessionActive().
		if( !hasCurrentPlaybackTake( slot.state ) )
		{
			continue;
		}

		view.playing = true;
		view.scene = slot.scene;
		view.startedTick = slot.state.startedTick;

		// What the cell holds. Absent content leaves patternId < 0, which is the
		// pre-#597 behaviour: the column is taken over and renders nothing.
		const SessionSlotContent* content = m_slotContent.find( slot.track, slot.scene );
		tick_t start = 0;
		if( content != nullptr )
		{
			view.patternId = content->patternId;
			view.loopLengthTicks = content->loopLengthTicks;
			view.audio = content->audio;
			view.clip = content->clip;  // WF-055: an audio cell's clip, rendered by SessionCellPlayHandle
			start = content->startTicks;  // WF-060: the cell's own start inside its clip
		}

		// Where in the clip this period starts: the session clock minus the
		// launch the slot is currently playing - or, for a legato launch, minus
		// the phase origin it inherited from the clip it took over (E1) - wrapped
		// by the clip's own length when the model published one.
		const tick_t origin = slot.phaseOriginFor == slot.state.startedTick ? slot.phaseOrigin : slot.state.startedTick;
		tick_t position = m_positionTicks - origin;
		if( position < 0 )
		{
			position = 0;
		}
		if( view.loopLengthTicks > 0 )
		{
			position %= view.loopLengthTicks;
		}
		// A cell's start is model data (any int); checked here so a huge one saturates instead
		// of wrapping a negative position into the render. position >= 0, so only a positive start can overflow.
		const tick_t headroom = std::numeric_limits<tick_t>::max() - position;
		position = start > headroom ? std::numeric_limits<tick_t>::max() : position + start;
		view.positionTicks = position;
		return view;   // the column's first active slot is the one playing
	}
	return view;
}

bool publishSessionCell( SessionScheduler& scheduler, int track, int scene, const ClipSlot& slot ) noexcept
{
	// A MIDI cell publishes the pattern it references. Anything else -
	// an empty cell, or an audio cell (whose playback path is a later
	// slice) - publishes "nothing to render" explicitly, so a cell that
	// changed kind stops rendering instead of keeping a stale pattern.
	const int patternId = slot.isEmpty() ? -1 : slot.patternId();
	// WF-055: an audio cell's clip, loaded (and its column's track given a renderer) here, on the
	// model thread; nullptr for every other cell, so a cell that stopped being audio stops sounding.
	Song* song = Engine::getSong();
	sessionaudio::Prepared audio;
	if( song != nullptr && slot.type() == ClipSlot::Type::Audio )
	{
		audio = sessionaudio::prepare( *song, track, slot, song->getTempo() );
	}
	const SampleBuffer* clip = audio.clip;

	// The loop length is left 0: PatternStore::play wraps the position
	// by the pattern's own length (src/core/PatternStore.cpp:56), so the
	// render is correct without the model computing one, and a length
	// published here would be a second source of truth for it.
	return scheduler.publishSlotContent( track, scene, patternId, 0, slot.legato(), slot.loopStart(), clip, audio.shape );
}

std::size_t sessionContentCommandCount( const SessionModel& model ) noexcept
{
	std::size_t cells = 0;
	for( int track = 0; track < model.trackCount(); ++track )
	{
		for( int scene = 0; scene < model.sceneCount(); ++scene )
		{
			if( !model.slot( track, scene ).isEmpty() )
			{
				++cells;
			}
		}
	}
	return cells;
}

int publishSessionSlotContent( SessionScheduler& scheduler, const SessionModel& model ) noexcept
{
	const int tracks = model.trackCount();
	const int scenes = model.sceneCount();
	int published = 0;
	for( int track = 0; track < tracks; ++track )
	{
		for( int scene = 0; scene < scenes; ++scene )
		{
			// An empty cell costs no queue entry (4927): the queue is bounded and the grid may hold
			// 256 x 512 cells, so a push per cell filled it with "nothing to render" before the cells
			// that hold content were reached. Cells that lost their content are published by
			// syncSessionLauncher at the edit (which resets the launcher when it cannot), not here.
			const ClipSlot& slot = model.slot( track, scene );
			if( slot.isEmpty() )
			{
				continue;
			}
			if( publishSessionCell( scheduler, track, scene, slot ) )
			{
				++published;
			}
		}
	}
	return published;
}

bool SessionScheduler::requestJump( int track, int scene, tick_t position ) noexcept
{
	Command command{ track, scene, LaunchCommandType::Jump };
	command.position = position;
	return enqueue( command );
}

bool SessionScheduler::applyJump( const Command& command ) noexcept
{
	// Audio thread, from drainCommands(): the playing slot's phase now counts from a tick that puts it
	// `position` into its clip. A slot that is not playing ignores it (nothing to move).
	if( command.type != LaunchCommandType::Jump ) { return false; }
	ActiveSlot* slot = findSlot( command.track, command.scene );
	if( slot != nullptr && ( slot->state.phase == SlotPhase::Playing || slot->state.phase == SlotPhase::StopPending ) )
	{
		// 'position' is into the clip; the rendered position adds the cell's start, so take it off here (review W3-batchA A2).
		const SessionSlotContent* content = m_slotContent.find( command.track, command.scene );
		const tick_t start = content != nullptr ? content->startTicks : 0;
		slot->phaseOrigin = m_positionTicks - std::max<tick_t>( 0, command.position - start );
		slot->phaseOriginFor = slot->state.startedTick;
	}
	return true;
}

} // namespace lmms
