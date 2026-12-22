/*
 * AutomationClip.cpp - implementation of class AutomationClip which
 *                         holds dynamic values
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2006-2008 Javier Serrano Polo <jasp00/at/users.sourceforge.net>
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

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "AutomationRamp.h"
#include "AutomationClip.h"
#include "AutomationLatency.h"

#include "AudioEngine.h"

#include "AutomationNode.h"
#include "AutomationClipView.h"
#include "AutomationTrack.h"
#include "KeyboardShortcuts.h"
#include "LocaleHelper.h"
#include "Note.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "RealtimeScope.h"
#include "Song.h"


namespace lmms
{

void queueAutomationClipWrite(AutomationClip* clip, const TimePos& time, float value) noexcept;

int AutomationClip::s_quantization = 1;
const float AutomationClip::DEFAULT_MIN_VALUE = 0;
const float AutomationClip::DEFAULT_MAX_VALUE = 1;

std::atomic<std::int64_t> AutomationClip::s_pendingWriteTotal{ 0 };


namespace
{

/*! One pending write, packed into a single 64-bit word: the tick in the high
 *  half, the value's bit pattern in the low half. A tick is a tick_t (32 bits)
 *  and a value is a float (32 bits), so both fit exactly - and because the
 *  whole write is one atomic word, the render thread that stores it and the
 *  control thread that reads it can never see half of one write and half of
 *  another. */
std::uint64_t packPendingWrite(tick_t tick, float value)
{
	return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(tick)) << 32)
		| static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(value));
}

std::pair<tick_t, float> unpackPendingWrite(std::uint64_t packed)
{
	const auto tick = static_cast<tick_t>(static_cast<std::int32_t>(packed >> 32));
	const auto value = std::bit_cast<float>(static_cast<std::uint32_t>(packed));
	return { tick, value };
}

#ifdef LMMS_TESTING
/*! The seam's report of a CONTENDED guard acquisition: the changing thread
 *  really tried to take the render's lock, and the render held it. */
void reportContendedGuardAcquisition( void* )
{
	if( AutomationClip::s_targetChangeProbe != nullptr )
	{
		AutomationClip::s_targetChangeProbe( AutomationClip::TargetChangePoint::Holding );
	}
}
#endif

/*! Takes the engine's change guard - the lock the render thread holds for a
 *  whole render period, and which keeps the render thread out of the clip's
 *  target list while a change runs.
 *
 *  In a test build the guard reports a CONTENDED acquisition through the
 *  clip's target-change seam: the report is made at the acquisition itself, so
 *  a test can observe that the changing thread really reached the guard (and
 *  was held off by the render) instead of inferring it from a timeout on a
 *  thread that may not have run yet.
 */
AudioEngine::RequestChangesGuard targetChangeGuard( AudioEngine* engine )
{
	if( engine == nullptr ) { return {}; }
#ifdef LMMS_TESTING
	return engine->requestChangesGuardForTest( &reportContendedGuardAcquisition, nullptr );
#else
	return engine->requestChangesGuard();
#endif
}

} // namespace


AutomationClip::AutomationClip( AutomationTrack * _auto_track ) :
	Clip( _auto_track ),
	m_autoTrack( _auto_track ),
	m_objects(),
	m_tension( 1.0 ),
	m_progressionType( ProgressionType::Discrete ),
	m_dragging( false ),
	m_isRecording( false ),
	m_lastRecordedValue( 0 )
{
	changeLength( TimePos( 1, 0 ) );
}


int AutomationClip::latencyFrames() const
{
	const auto snapshot = AutomationLatency::instance().readSnapshot();
	return snapshot.latencyFrames(this);
}


/*! The copy constructor's target list (cluster new-p15-272): read while holding
 *  @a source's clip mutex, because addObject() and removeObject() change that
 *  vector under the same mutex - an unlocked copy can copy the vector in the
 *  middle of one of those changes. The mutex is recursive, so the constructor's
 *  own locked block for the time map still takes it as its owner.
 */
AutomationClip::objectVector AutomationClip::targetListForCopy( const AutomationClip & source )
{
	QMutexLocker m( &source.m_clipMutex );
	objectVector targets = source.m_objects;
#ifdef LMMS_TESTING
	if( s_copyTargetsProbe != nullptr ) { s_copyTargetsProbe( &source ); }
#endif
	return targets;
}


AutomationClip::AutomationClip( const AutomationClip & _clip_to_copy ) :
	Clip(_clip_to_copy),
	m_autoTrack( _clip_to_copy.m_autoTrack ),
	m_objects( targetListForCopy( _clip_to_copy ) ),
	// Published from the list taken above, so the copy never reports a live
	// target that is not one of its own.
	m_liveTarget( nullptr ),
	m_tension( _clip_to_copy.m_tension ),
	m_progressionType(_clip_to_copy.m_progressionType.load(std::memory_order_relaxed)),
	m_relative(_clip_to_copy.isRelative()),
	m_rampSetting(_clip_to_copy.m_rampSetting.load(std::memory_order_relaxed)),
	m_dragging(false),
	m_isRecording(_clip_to_copy.isRecording()),
	m_lastRecordedValue(0)
{
	// Locks the mutex of the copied AutomationClip to make sure it
	// doesn't change while it's being copied
	{
		QMutexLocker m(&_clip_to_copy.m_clipMutex);

		for( timeMap::const_iterator it = _clip_to_copy.m_timeMap.begin();
					it != _clip_to_copy.m_timeMap.end(); ++it )
		{
			// Copies the automation node (in/out values and in/out tangents)
			m_timeMap[POS(it)] = it.value();
			// Sets the node's clip to this one
			m_timeMap[POS(it)].setClip(this);
		}
	}
	// The live target comes from the same list the copy took under the lock.
	publishLiveTarget();
	// The copy carries the original's targets. Told with no clip mutex held: growing the audio thread's
	// scratch takes the engine change lock, which the render holds while it takes this mutex.
	if( Song* song = Engine::getSong() ) { song->noteAutomationGrowth( 0, m_objects.size() ); }
	// The copy's upstream latency is its source's, and the copy is already in its track (Clip's copy
	// constructor added it there): publish it now, so a clone is read compensated from its first block
	// instead of reading uncompensated until the next latency poll.
	AutomationLatency::instance().refreshAfterClipEdit();
}

bool AutomationClip::addObject( AutomatableModel * _obj, bool _search_dup )
{
#ifdef LMMS_TESTING
	// The test seam: the thread is inside the change, before it takes the guard.
	if( s_targetChangeProbe != nullptr ) { s_targetChangeProbe( TargetChangePoint::Before ); }
#endif
	/*! The engine change guard comes FIRST, before the clip mutex - the order
	 *  removeObject() takes it in, and the order the render thread takes the two
	 *  in (it holds the engine's change lock for the whole render period and
	 *  takes the clip mutex inside it).
	 *
	 *  The guard is what makes the push_back() below safe: the render thread
	 *  walks this clip's targets through objects(), which hands the walk a
	 *  REFERENCE to the vector after the clip mutex is released, so a
	 *  push_back() that reallocates the vector while that walk is running pulls
	 *  the ground out from under the reader. The guard waits for the running
	 *  render period to finish and keeps the render thread out until the list
	 *  is consistent again.
	 */
	AudioEngine* const engine = Engine::audioEngine();
	const auto changes = targetChangeGuard( engine );
	// Declared before the lock so it runs after the lock is released (see the copy constructor).
	bool added = false;
	struct TellSong
	{
		const bool& added;
		~TellSong()
		{
			if( !added ) { return; }
			if( Song* song = Engine::getSong() ) { song->noteAutomationGrowth( 0, 1 ); }
			// How far upstream the clip's target is read changed with its target list: publish it now, so a
			// clip that is created and then given its target is compensated from its first block instead of
			// reading uncompensated until the next latency poll.
			AutomationLatency::instance().refreshAfterClipEdit();
		}
	} tellSong{ added };
	QMutexLocker m(&m_clipMutex);

	if (_search_dup && std::find(m_objects.begin(), m_objects.end(), _obj) != m_objects.end())
	{
		return false;
	}

	// the automation track is unconnected and there is nothing in the track
	if (m_objects.empty() && hasAutomation() == false)
	{
		// then initialize first value
		putValue( TimePos(0), _obj->inverseScaledValue( _obj->value<float>() ), false );
	}

	m_objects.push_back(_obj);
	publishLiveTarget();

	connect( _obj, SIGNAL(destroyed(lmms::jo_id_t)),
			this, SLOT(objectDestroyed(lmms::jo_id_t)),
						Qt::DirectConnection );
	added = true;

	emit dataChanged();

	return true;
}




bool AutomationClip::removeObject( AutomatableModel * _obj )
{
#ifdef LMMS_TESTING
	// The test seam: the thread is inside the change, before it takes the guard.
	if( s_targetChangeProbe != nullptr ) { s_targetChangeProbe( TargetChangePoint::Before ); }
#endif
	AudioEngine* const engine = Engine::audioEngine();
	const auto changes = targetChangeGuard( engine );
	bool willRemove = false;
	{
		QMutexLocker m(&m_clipMutex);
		willRemove = std::find(m_objects.begin(), m_objects.end(), _obj) != m_objects.end();
	}
	if (!willRemove) { return false; }

	// One journal checkpoint on the clip itself, before the erase, so
	// detachTrackAutomation (ControlTrackRoleLinks.cpp) and the GUI
	// disconnect are undoable too. addJournalCheckPoint serialises the clip,
	// which takes m_clipMutex again (recursive), so release it first:
	// serialising while holding it would still work but would leave the
	// clip locked for the whole XML build. During a command dispatch the
	// registry folds this checkpoint into the command's single step
	// (mergeCheckpointsSince), and during a restore journalling is off,
	// so this adds no dishonest second step there.
	if (isJournalling()) { addJournalCheckPoint(); }

	QMutexLocker m(&m_clipMutex);
	auto it = std::find(m_objects.begin(), m_objects.end(), _obj);
	if (it == m_objects.end()) { return false; }

	m_objects.erase(it);
	publishLiveTarget();
	emit dataChanged();
	return true;
}




void AutomationClip::setProgressionType(
					ProgressionType _new_progression_type )
{
	QMutexLocker m(&m_clipMutex);

	if ( _new_progression_type == ProgressionType::Discrete ||
		_new_progression_type == ProgressionType::Linear ||
		_new_progression_type == ProgressionType::CubicHermite )
	{
		m_progressionType.store(_new_progression_type, std::memory_order_relaxed);
		emit dataChanged();
	}
}




void AutomationClip::setTension( QString _new_tension )
{
	QMutexLocker m(&m_clipMutex);

	bool ok;
	float nt = LocaleHelper::toFloat(_new_tension, & ok);

	if( ok && nt > -0.01 && nt < 1.01 )
	{
		m_tension = nt;
	}
}




const AutomatableModel * AutomationClip::firstObject() const
{
	QMutexLocker m(&m_clipMutex);

	AutomatableModel* model;
	if (!m_objects.empty() && (model = m_objects.front()) != nullptr)
	{
		return model;
	}

	static FloatModel fm(0, DEFAULT_MIN_VALUE, DEFAULT_MAX_VALUE, 0.001f);
	return &fm;
}




float AutomationClip::preFirstValueLocked( const AutomatableModel * target ) const
{
	// A relative (trim) clip's value is an offset from the range's middle, not a
	// parameter value (applyRelativeClips), so it keeps its old pre-first 0.
	if( isRelative() )
	{
		return 0.0f;
	}
	const AutomatableModel* model = target;
	if( model == nullptr && !m_objects.empty() )
	{
		model = m_objects.front().data();
	}
	if( model == nullptr )
	{
		return 0.0f;
	}
	// The map stores inverse-scaled values (playback applies scaledValue), so the
	// authored initial value goes through the same conversion the nodes do.
	return model->inverseScaledValue( model->initValue<float>() );
}




const AutomationClip::objectVector& AutomationClip::objects() const
{
	{
		QMutexLocker m(&m_clipMutex);
	}
#ifdef LMMS_TESTING
	// Probe the exact unlocked interval before the legacy reference is consumed.
	if (s_objectsReadProbe != nullptr) { s_objectsReadProbe(this); }
#endif

	return m_objects;
}




AutomationClip::objectVector AutomationClip::objectsSnapshot() const
{
	QMutexLocker m(&m_clipMutex);
	return m_objects;
}



bool AutomationClip::hasObjects() const
{
	QMutexLocker m(&m_clipMutex);
	return !m_objects.empty();
}




TimePos AutomationClip::timeMapLength() const
{
	QMutexLocker m(&m_clipMutex);

	TimePos one_bar = TimePos(1, 0);
	if (m_timeMap.isEmpty()) { return one_bar; }

	timeMap::const_iterator it = m_timeMap.end();
	auto last_tick = static_cast<tick_t>(POS(std::prev(it)));
	// if last_tick is 0 (single item at tick 0)
	// return length as a whole bar to prevent disappearing Clip
	if (last_tick == 0) { return one_bar; }

	return TimePos(last_tick);
}




void AutomationClip::updateLength()
{
	// Technically it only matters if the clip has been resized from the right, but this
	// checks if it has been resized from either direction.
	if (getAutoResize())
	{
		if (m_autoTrack != nullptr && m_autoTrack->trackContainer() == Engine::patternStore())
		{
			// If inside a pattern, the clip is always the length of it.
			changeLength(TimePos::ticksPerBar() * Engine::patternStore()->lengthOfPattern(m_autoTrack->getClipNum(this)));
			return;
		}
		// Using 1 bar as the min length for an un-resized clip. 
		// This does not prevent the user from resizing the clip to be less than a bar later on.
		changeLength(std::max(TimePos::ticksPerBar(), static_cast<tick_t>(timeMapLength())));
		setStartTimeOffset(TimePos(0));
	}
}




/**
 * @brief Puts an automation node on the timeMap with the given value.
 *        The inValue and outValue of the created node will be the same.
 * @param TimePos time to add the node to
 * @param Float inValue and outValue of the node
 * @param Boolean True to quantize the position (defaults to true)
 * @param Boolean True to ignore unquantized surrounding nodes (defaults to true)
 * @return TimePos of the recently added automation node
 */
TimePos AutomationClip::putValue(
	const TimePos & time,
	const float value,
	const bool quantPos,
	const bool ignoreSurroundingPoints
)
{
	QMutexLocker m(&m_clipMutex);

	cleanObjects();

	TimePos newTime = quantPos ? Note::quantized(time, quantization()) : time;
	newTime = std::max(TimePos(0), newTime);

	// Create a node or replace the existing one on newTime
	m_timeMap[newTime] = AutomationNode(this, value, newTime);

	timeMap::iterator it = m_timeMap.find(newTime);

	// Remove control points that are covered by the new points
	// quantization value. Control Key to override
	if (!ignoreSurroundingPoints)
	{
		// We need to check that to avoid removing nodes from
		// newTime + 1 to newTime (removing the node we are adding)
		if (quantization() > 1)
		{
			// Remove nodes between the quantization points, them not
			// being included
			removeNodes(newTime + 1, newTime + quantization() - 1);
		}
	}
	if (it != m_timeMap.begin()) { --it; }
	generateTangents(it, 3);

	updateLength();

	emit dataChanged();

	return newTime;
}




/**
 * @brief Puts an automation node on the timeMap with the given inValue
 *        and outValue.
 * @param TimePos time to add the node to
 * @param Float inValue of the node
 * @param Float outValue of the node
 * @param Boolean True to quantize the position (defaults to true)
 * @param Boolean True to ignore unquantized surrounding nodes (defaults to true)
 * @return TimePos of the recently added automation node
 */
TimePos AutomationClip::putValues(
	const TimePos & time,
	const float inValue,
	const float outValue,
	const bool quantPos,
	const bool ignoreSurroundingPoints
)
{
	QMutexLocker m(&m_clipMutex);

	cleanObjects();

	TimePos newTime = quantPos ? Note::quantized(time, quantization()) : time;
	newTime = std::max(TimePos(0), newTime);

	// Create a node or replace the existing one on newTime
	m_timeMap[newTime] = AutomationNode(this, inValue, outValue, newTime);

	timeMap::iterator it = m_timeMap.find(newTime);

	// Remove control points that are covered by the new points
	// quantization value. Control Key to override
	if (!ignoreSurroundingPoints)
	{
		// We need to check that to avoid removing nodes from
		// newTime + 1 to newTime (removing the node we are adding)
		if (quantization() > 1)
		{
			// Remove nodes between the quantization points, them not
			// being included
			removeNodes(newTime + 1, newTime + quantization() - 1);
		}
	}
	if (it != m_timeMap.begin()) { --it; }
	generateTangents(it, 3);

	updateLength();

	emit dataChanged();

	return newTime;
}




void AutomationClip::removeNode(const TimePos & time)
{
	QMutexLocker m(&m_clipMutex);

	cleanObjects();

	m_timeMap.remove( time );
	timeMap::iterator it = m_timeMap.lowerBound(time);
	if( it != m_timeMap.begin() )
	{
		--it;
	}
	generateTangents(it, 3);

	updateLength();

	emit dataChanged();
}




/**
 * @brief Removes all automation nodes between the given ticks
 * @param Int first tick of the range
 * @param Int second tick of the range
 */
void AutomationClip::removeNodes(const int tick0, const int tick1)
{
	if (tick0 == tick1)
	{
		removeNode(TimePos(tick0));
		return;
	}

	auto start = TimePos(std::min(tick0, tick1));
	auto end = TimePos(std::max(tick0, tick1));

	// Make a list of TimePos with nodes to be removed
	// because we can't simply remove the nodes from
	// the timeMap while we are iterating it.
	std::vector<TimePos> nodesToRemove;

	for (auto it = m_timeMap.lowerBound(start), endIt = m_timeMap.upperBound(end); it != endIt; ++it)
	{
		nodesToRemove.push_back(POS(it));
	}

	for (auto node: nodesToRemove)
	{
		removeNode(node);
	}
}




/**
 * @brief Resets the outValues of all automation nodes between the given ticks
 * @param Int first tick of the range
 * @param Int second tick of the range
 */
void AutomationClip::resetNodes(const int tick0, const int tick1)
{
	if (tick0 == tick1)
	{
		auto it = m_timeMap.find(TimePos(tick0));
		if (it != m_timeMap.end()) { it.value().resetOutValue(); }
		return;
	}

	auto start = TimePos(std::min(tick0, tick1));
	auto end = TimePos(std::max(tick0, tick1));

	for (auto it = m_timeMap.lowerBound(start), endIt = m_timeMap.upperBound(end); it != endIt; ++it)
	{
		it.value().resetOutValue();
	}
}




void AutomationClip::resetTangents(const int tick0, const int tick1)
{
	if (tick0 == tick1)
	{
		auto it = m_timeMap.find(TimePos(tick0));
		if (it != m_timeMap.end())
		{
			it.value().setLockedTangents(false);
			generateTangents(it, 1);
		}
		return;
	}

	TimePos start = TimePos(std::min(tick0, tick1));
	TimePos end = TimePos(std::max(tick0, tick1));

	for (auto it = m_timeMap.lowerBound(start), endIt = m_timeMap.upperBound(end); it != endIt; ++it)
	{
		it.value().setLockedTangents(false);
		generateTangents(it, 1);
	}
}




void AutomationClip::recordValue(TimePos time, float value)
{
	if (RealtimeScope::isActive())
	{
		queueAutomationClipWrite(this, time, value);
		return;
	}

	QMutexLocker m(&m_clipMutex);

	if( value != m_lastRecordedValue )
	{
		putValue(time - startTimeOffset(), value, true);
		m_lastRecordedValue = value;
	}
	else if( valueAt(time - startTimeOffset()) != value )
	{
		removeNode(time - startTimeOffset());
	}
}




//! The writes the render thread queues for the control thread (cluster 5388).
//! See the header for the contract: the render thread never allocates and never
//! blocks, and a write is never dropped because the store is full - it takes
//! the place of the clip's newest pending write instead, and the write it
//! replaced is counted.
void AutomationClip::queuePendingWrite(tick_t tick, float value) noexcept
{
	const auto packed = packPendingWrite(tick, value);
	const auto count = m_pendingWriteCount.load(std::memory_order_relaxed);
	const auto applied = m_pendingWriteApplied.load(std::memory_order_acquire);

	if (count - applied >= PendingWriteCapacity)
	{
		// The clip's store is full. The newest write wins: it is the value the
		// control is at right now, and a curve that ends at the value the user
		// last dialled is worth more than the intermediate point it replaces.
		const bool replacingLatest = m_pendingLatestSet.load(std::memory_order_relaxed);
		if (replacingLatest)
		{
			m_pendingWriteMerges.fetch_add(1, std::memory_order_relaxed);
		}
		else
		{
			// Count pending writes, not arrivals that overwrite an already queued
			// latest value; the drain decrements this once for this slot.
			s_pendingWriteTotal.fetch_add(1, std::memory_order_relaxed);
		}
		m_pendingLatest.store(packed, std::memory_order_relaxed);
		m_pendingLatestSet.store(true, std::memory_order_release);
		return;
	}

	// Publish the count before the write so the control thread cannot miss work.
	s_pendingWriteTotal.fetch_add(1, std::memory_order_relaxed);
	m_pendingWrites[count % PendingWriteCapacity].store(packed, std::memory_order_relaxed);
	m_pendingWriteCount.store(count + 1, std::memory_order_release);
}




std::size_t AutomationClip::applyPendingWrites()
{
	std::size_t applied = 0;
	const auto count = m_pendingWriteCount.load(std::memory_order_acquire);
	auto index = m_pendingWriteApplied.load(std::memory_order_relaxed);

	while (index < count)
	{
		const auto write = unpackPendingWrite(m_pendingWrites[index % PendingWriteCapacity]
			.load(std::memory_order_acquire));
		// Applied before the index is published: a write is applied at least
		// once, never lost because the control thread was interrupted.
		recordValue(TimePos(write.first), write.second);
		++index;
		m_pendingWriteApplied.store(index, std::memory_order_release);
		++applied;
		s_pendingWriteTotal.fetch_sub(1, std::memory_order_relaxed);
	}

	// The newest write, kept while the store was full. It is newer than every
	// write applied above, so it goes last.
	if (m_pendingLatestSet.exchange(false, std::memory_order_acq_rel))
	{
		const auto write = unpackPendingWrite(m_pendingLatest.load(std::memory_order_relaxed));
		recordValue(TimePos(write.first), write.second);
		++applied;
		s_pendingWriteTotal.fetch_sub(1, std::memory_order_relaxed);
	}

	return applied;
}




std::size_t AutomationClip::pendingWriteCount() const noexcept
{
	const auto count = m_pendingWriteCount.load(std::memory_order_acquire);
	const auto applied = m_pendingWriteApplied.load(std::memory_order_acquire);
	const auto queued = count > applied ? count - applied : 0;
	return queued + (m_pendingLatestSet.load(std::memory_order_acquire) ? 1 : 0);
}




void AutomationClip::discardPendingWrites()
{
	const auto dropped = pendingWriteCount();
	const auto applied = m_pendingWriteApplied.load(std::memory_order_acquire);
	m_pendingWriteCount.store(applied, std::memory_order_release);
	m_pendingLatestSet.store(false, std::memory_order_release);
	s_pendingWriteTotal.fetch_sub(static_cast<std::int64_t>(dropped), std::memory_order_relaxed);
}




AutomationClip::~AutomationClip()
{
	// The writes this clip had queued die with it. The session-wide count of
	// queued writes follows, or the control thread's drain would keep looking
	// for work that no longer exists.
	s_pendingWriteTotal.fetch_sub(pendingWriteCount(), std::memory_order_relaxed);
}




/**
 * @brief Set the position of the point that is being dragged.
 *        Calling this function will also automatically set m_dragging to true.
 *        When applyDragValue() is called, m_dragging is set back to false.
 * @param TimePos of the node being dragged
 * @param Float with the value to assign to the point being dragged
 * @param Boolean. True to snip x position
 * @param Boolean. True to ignore unquantized surrounding nodes
 * @return TimePos with current time of the dragged value
 */
TimePos AutomationClip::setDragValue(
	const TimePos & time,
	const float value,
	const bool quantPos,
	const bool controlKey
)
{
	QMutexLocker m(&m_clipMutex);

	if (m_dragging == false)
	{
		TimePos newTime = quantPos ? Note::quantized(time, quantization()) : time;

		// We will keep the same outValue only if it's different from the
		// inValue
		m_dragKeepOutValue = false;

		// We will set the tangents back to what they were if the node had
		// its tangents locked
		m_dragLockedTan = false;

		// Check if we already have a node on the position we are dragging
		// and if we do, store the outValue so the discrete jump can be kept
		// and information about the tangents
		timeMap::iterator it = m_timeMap.find(newTime);
		if (it != m_timeMap.end())
		{
			// If we don't have a discrete jump, the outValue will be the
			// same as the inValue
			if (OFFSET(it) != 0)
			{
				m_dragKeepOutValue = true;
				m_dragOutValue = OUTVAL(it);
			}
			// For the tangents, we will only keep them if the tangents were
			// locked
			if (LOCKEDTAN(it))
			{
				m_dragLockedTan = true;
				m_dragInTan = INTAN(it);
				m_dragOutTan = OUTTAN(it);
			}
		}

		this->removeNode(newTime);
		m_oldTimeMap = m_timeMap;
		m_dragging = true;
	}

	//Restore to the state before it the point were being dragged
	m_timeMap = m_oldTimeMap;

	generateTangents();

	TimePos returnedPos;

	if (m_dragKeepOutValue)
	{
		returnedPos = this->putValues(time, value, m_dragOutValue, quantPos, controlKey);
	}
	else
	{
		returnedPos = this->putValue(time, value, quantPos, controlKey);
	}

	// Set the tangents on the newly created node if they were locked
	// before dragging
	if (m_dragLockedTan)
	{
		timeMap::iterator it = m_timeMap.find(returnedPos);
		if (it != m_timeMap.end())
		{
			it.value().setInTangent(m_dragInTan);
			it.value().setOutTangent(m_dragOutTan);
			it.value().setLockedTangents(true);
		}
	}

	return returnedPos;
}




/**
 * @brief After the point is dragged, this function is called to apply the change.
 */
void AutomationClip::applyDragValue()
{
	QMutexLocker m(&m_clipMutex);

	m_dragging = false;
}




float AutomationClip::valueAt( const TimePos & _time, bool * beforeFirstNode ) const
{
	QMutexLocker m(&m_clipMutex);

	if( beforeFirstNode != nullptr ) { *beforeFirstNode = false; }

	if( m_timeMap.isEmpty() )
	{
		return 0;
	}

	// If we have a node at that time, just return its value
	if (m_timeMap.contains(_time))
	{
		// When the time is exactly the node's time, we want the inValue
		return m_timeMap[_time].getInValue();
	}

	// lowerBound returns next value with equal or greater key. Since we already
	// checked if the key contains a node, we know the returned node has a greater
	// key than _time. Therefore we take the previous element to calculate the current value
	timeMap::const_iterator v = m_timeMap.lowerBound(_time);

	if( v == m_timeMap.begin() )
	{
		// Q050-037: _time is before the FIRST node. The curve has not begun, so
		// the clip holds the authored parameter's initial value rather than the
		// arbitrary 0 (the parameter's minimum) that used to slam the control
		// down on every start and return to the beginning. A point at tick 0 is
		// simply the first node, so it remains the explicit start value.
		// A relative (trim) clip is unchanged: it still reads 0 here.
		if( isRelative() )
		{
			return 0;
		}
		if( beforeFirstNode != nullptr ) { *beforeFirstNode = true; }
		return preFirstValueLocked( nullptr );
	}

	const auto pv = std::prev(v);

	if( v == m_timeMap.end() )
	{
		// When the time is after the last node, we want the outValue of it
		return OUTVAL(pv);
	}

	const std::int64_t offset = static_cast<std::int64_t>(_time.getTicks()) - POS(pv);
	return valueAt(pv, offset);
}




// This method will get the value at an offset from a node, so we use the outValue of
// that node and the inValue of the next node for the calculations.
float AutomationClip::valueAt( timeMap::const_iterator v, std::int64_t offset ) const
{
	QMutexLocker m(&m_clipMutex);

	return sampleSegment(v, offset).value;
}



/*! cluster new-p15-21: the value and the slope of one segment, in ONE place, so a caller that has to
 *  re-anchor a curve at a tick (Note::splitDetuning) reads exactly the shape valueAt() plays - the two
 *  can never drift apart. @a v is the segment's start and @a offset is a tick from it.
 *
 *  The slope is the rate the segment's value changes at, in curve units per tick. A held segment
 *  (Discrete, a Hold point, before the first node, after the last) reports 0, which is the truth: its
 *  value does not move. Caller holds m_clipMutex. */
AutomationClip::CurveSample AutomationClip::sampleSegment( timeMap::const_iterator v, std::int64_t offset ) const
{
	CurveSample out{ OUTVAL(v), 0.f };
	auto const nv = std::next(v);
	const std::int64_t tickSpan = nv == m_timeMap.end()
		? 0 : static_cast<std::int64_t>(POS(nv)) - POS(v);
	if( tickSpan > 0 )
	{
		// 0.5.0 ED-185: a point may carry its own curve to the next point.
		const AutomationNode::Curve curve = v.value().curve();
		if (curve == AutomationNode::Curve::Bend)
		{
			out.value = bendValueAt(v, offset);
			out.slope = bendSlopeAt(v, offset);
		}
		else
		{
			const ProgressionType type = curve == AutomationNode::Curve::Clip
				? m_progressionType.load(std::memory_order_relaxed)
				: curve == AutomationNode::Curve::Hold ? ProgressionType::Discrete
				: curve == AutomationNode::Curve::Linear ? ProgressionType::Linear : ProgressionType::CubicHermite;
			out = progressionSample(v, nv, offset, tickSpan, type);
		}
	}
	// When the time is exactly the node's time, the value is its inValue (as valueAt() has always
	// answered); the slope stays the one of the segment that starts there.
	if (offset == 0) { out.value = INVAL(v); }
	return out;
}



/*! The value @a v -> @a nv holds at @a offset, and its slope. The value expressions are valueAt()'s
 *  own, term for term, so this refactor cannot move a single sample. */
AutomationClip::CurveSample AutomationClip::progressionSample( timeMap::const_iterator v,
	timeMap::const_iterator nv, std::int64_t offset, std::int64_t tickSpan, ProgressionType type ) const
{
	if (type == ProgressionType::Discrete)
	{
		return { OUTVAL(v), 0.f };
	}
	if( type == ProgressionType::Linear )
	{
		float slope =
			(INVAL(nv) - OUTVAL(v))
			/ static_cast<float>(tickSpan);

		return { OUTVAL(v) + offset * slope, slope };
	}

	// Implements a Cubic Hermite spline as explained at:
	// http://en.wikipedia.org/wiki/Cubic_Hermite_spline#Unit_interval_.280.2C_1.29
	//
	// Note that we are not interpolating a 2 dimensional point over
	// time as the article describes.  We are interpolating a single
	// value: y.  To make this work we map the values of x that this
	// segment spans to values of t for t = 0.0 -> 1.0 and scale the
	// tangents _m1 and _m2
	const float numValues = static_cast<float>(tickSpan);
	float t = static_cast<float>(static_cast<double>(offset) / static_cast<double>(tickSpan));
	float m1 = OUTTAN(v) * numValues * m_tension;
	float m2 = INTAN(nv) * numValues * m_tension;

	auto t2 = t * t, t3 = t2 * t;
	const float value =
		  (2 * t3 - 3 * t2 + 1) * OUTVAL(v)
		+ (t3 - 2 * t2 + t) * m1
		+ (-2 * t3 + 3 * t2) * INVAL(nv)
		+ (t3 - t2) * m2;
	// The spline's slope in ticks: d value/d t over the segment's span.
	const float rise =
		  (6 * t2 - 6 * t) * OUTVAL(v)
		+ (3 * t2 - 4 * t + 1) * m1
		+ (-6 * t2 + 6 * t) * INVAL(nv)
		+ (3 * t2 - 2 * t) * m2;
	return { value, rise / numValues };
}



AutomationClip::CurveSample AutomationClip::sampleAt( const TimePos & _time ) const
{
	QMutexLocker m(&m_clipMutex);

	return sampleAtLocked(_time);
}



AutomationClip::CurveSample AutomationClip::sampleAtLocked( const TimePos & _time ) const
{
	if( m_timeMap.isEmpty() ) { return { 0.f, 0.f }; }
	auto v = m_timeMap.lowerBound(_time);
	if( v == m_timeMap.end() )
	{
		// Past the last node the curve holds its outValue (valueAt()).
		return { OUTVAL(std::prev(v)), 0.f };
	}
	if( POS(v) == _time.getTicks() ) { return sampleSegment(v, 0); }
	if( v == m_timeMap.begin() )
	{
		// Before the first node the curve has not begun: it holds the initial value (Q050-037).
		return { preFirstValueLocked(nullptr), 0.f };
	}
	return sampleSegment(std::prev(v), static_cast<std::int64_t>(_time.getTicks()) - POS(std::prev(v)));
}



AutomationClip::CurveSample AutomationClip::sampleBefore( const TimePos & _time ) const
{
	QMutexLocker m(&m_clipMutex);

	auto next = m_timeMap.lowerBound(_time);
	if( next == m_timeMap.end() || POS(next) != _time.getTicks() )
	{
		// No point on the time: the segment that contains it is the one valueAt() reads.
		return sampleAtLocked(_time);
	}
	if( next == m_timeMap.begin() )
	{
		// A point on the very first node: nothing precedes it, so the curve held its initial value.
		return { preFirstValueLocked(nullptr), 0.f };
	}
	return sampleSegment(std::prev(next), static_cast<std::int64_t>(_time.getTicks()) - POS(std::prev(next)));
}




/*! Sample-accurate automation (feature-list row 9,
 *  docs/SAMPLE-ACCURATE-AUTOMATION.md): the clip's own opt-in, and the ramp
 *  builder the audio thread calls once per block.
 *
 *  WHY ONE KNOT PER TICK BOUNDARY IS THE WHOLE CURVE. A clip's nodes live on
 *  integer ticks, and the stored value is linear in ticks between two of them,
 *  so inside one tick the curve is a straight line. An audio block covers a
 *  handful of ticks and the tick grid does not line up with the block grid: a
 *  block starts somewhere inside a tick and ends somewhere inside another. So a
 *  ramp carrying the curve's value at the block's first sample, at every tick
 *  boundary inside the block and at the block's end reproduces the curve at
 *  every frame in between.
 *
 *  EVERY BOUNDARY GETS TWO KNOTS - the frame just BEFORE it and the frame ON it
 *  - because the clip's default progression type is Discrete, where the value
 *  HOLDS for a whole tick and then jumps at the next node. Without the knot at
 *  `frame - 1` the ramp would ramp into the jump and smear it over the last
 *  tick. For Linear the two knots are one frame apart and the line between them
 *  is the curve to within one frame's slope.
 *
 *  It is an APPROXIMATION for CubicHermite, whose stored shape inside one tick
 *  is a cubic: the row's own limitation line says so, and the surface reports
 *  the progression type rather than implying an exactness it does not have.
 */
// R1.2: the knot cap holds for the densest block the engine renders (AutomationRamp.h).
static_assert( 2 * ( ( DEFAULT_BUFFER_SIZE * 999 * 48 ) / ( 22050 * 60 ) + 1 ) + 2 <= AutomationRamp::MaxKnots,
	"a 256-frame block at 999 BPM and 22.05 kHz must fit the automation ramp" );

void AutomationClip::setSampleAccurate( bool on )
{
	setRampSetting( on ? RampSetting::On : RampSetting::Off );
}


void AutomationClip::setRampSetting( RampSetting setting )
{
	QMutexLocker m(&m_clipMutex);
	m_rampSetting.store(setting, std::memory_order_relaxed);
}


float AutomationClip::rampValueAt( const TimePos & rel, float fraction, float preFirstValue ) const
{
	if( m_timeMap.isEmpty() )
	{
		return 0.0f;
	}

	const int ticks = static_cast<int>( rel.getTicks() );
	const timeMap::const_iterator last = std::prev( m_timeMap.end() );
	if( ticks >= POS( last ) )
	{
		// At or after the last node the curve holds the last node's out value -
		// exactly what valueAt(TimePos) returns past the end of the map.
		return OUTVAL( last );
	}

	// The segment that starts at the node at or before this tick is the one the
	// value moves along, so the value at the node itself is its OUT value:
	// valueAt(v, 0) returns the IN value, which is the limit the PREVIOUS
	// segment reaches, not the one this one starts from.
	const timeMap::const_iterator next = m_timeMap.upperBound( ticks );
	if( next == m_timeMap.begin() )
	{
		// Before the FIRST node no segment has started, and stepping back from
		// upperBound() would step off the map: the clip holds the same pre-first
		// value valueAt(TimePos) returns for the same ticks (Q050-037).
		return preFirstValue;
	}
	const timeMap::const_iterator v = std::prev( next );
	const int offset = ticks - POS( v );
	const float start = ( offset == 0 ) ? OUTVAL( v ) : valueAt( v, offset );
	const float end = valueAt( v, offset + 1 );
	return start + fraction * ( end - start );
}


void AutomationClip::addRampKnot( AutomationRamp & ramp, const TimePos & relClipStart,
	int frame, int frameOffsetInTick, double framesPerTick, float preFirstValue, tick_t patternLengthTicks ) const
{
	// The knot's own POSITION inside its tick, from the frame it is written on,
	// so a knot is exactly on the curve rather than at a rounded boundary.
	const double position = ( static_cast<double>( frameOffsetInTick ) + frame ) / framesPerTick;
	const int tickOffset = static_cast<int>( std::floor( position ) );
	const float fraction = static_cast<float>( position - tickOffset );

	TimePos rel = relClipStart + tickOffset;
	if( patternLengthTicks > 0 )
	{
		// Cluster 4483: a pattern clip's curve loops modulo the pattern length (the
		// per-tick nested read does the same - TrackContainer.cpp's patTime), so a knot
		// past the wrap reads the curve from its start. The transport jump splice
		// (new-p11-66) still covers seeks and play-position wraps.
		tick_t wrapped = rel.getTicks() % patternLengthTicks;
		if( wrapped < 0 ) { wrapped += patternLengthTicks; }
		rel = TimePos( wrapped );
	}
	else if( !isInPattern() )
	{
		rel = std::min( static_cast<int>( rel ), length() - startTimeOffset() );
	}
	// Cluster 4483 (port, round 3): pre-first is a property of THIS knot's
	// (wrapped) curve time, not only of a prefix before the block's first node.
	// A pattern wrap can return to the pre-first region in the middle of the
	// block, so mark every such knot for the per-target initial-value override.
	const bool preFirst = !isRelative() && m_timeMap.constBegin().key() > rel.getTicks();
	ramp.addKnot( static_cast<f_cnt_t>( frame ),
		rampValueAt( rel, fraction, preFirstValue ), preFirst );
}


void AutomationClip::writeBlockRamp( AutomationRamp & ramp, const TimePos & blockStart,
	f_cnt_t frames, double framesPerTick, int frameOffsetInTick,
	const AutomatableModel * target, f_cnt_t * firstNodeFrame ) const
{
	QMutexLocker m(&m_clipMutex);

	if( firstNodeFrame != nullptr ) { *firstNodeFrame = 0; }
	ramp.reset( frames );
	// BUG 19 (new-p10-510): a NaN passes "<= 0.0" and then never ends the tick
	// loop below, so the framesPerTick must be finite as well as positive.
	if( m_timeMap.isEmpty() || frames == 0 || !std::isfinite( framesPerTick ) || framesPerTick <= 0.0 )
	{
		return;
	}

	const TimePos relStart = blockStart - startPosition() - startTimeOffset();
	if( relStart < 0 )
	{
		return; // the block starts before this clip does
	}

	// Cluster 4483: a pattern clip's length in ticks, once for the whole block (clipNum
	// is the store slot its startPosition addresses), so addRampKnot can reduce knots
	// modulo the pattern length across a wrap. Zero when the clip is not in a pattern
	// or the store cannot name its length - the old unreduced read then stands.
	tick_t patternLengthTicks = 0;
	if( isInPattern() )
	{
		if( const PatternStore* patternStore = Engine::patternStore() )
		{
			const tick_t ticksPerBar = TimePos::ticksPerBar();
			if( ticksPerBar > 0 )
			{
				const int clipNum = static_cast<int>( startPosition().getTicks() / ticksPerBar );
				if( clipNum >= 0 )
				{
					const bar_t patternBars = patternStore->lengthOfPattern( clipNum );
					if( patternBars > 0 ) { patternLengthTicks = static_cast<tick_t>( patternBars ) * ticksPerBar; }
				}
			}
		}
	}

	const float preFirstValue = preFirstValueLocked( target );

	// Q050-037: report where the first node starts inside the block (frame 0
	// when it is at or before the block). A caller that publishes the same ramp
	// to several targets can then copy it and replace only the pre-first prefix
	// for a target whose authored initial value differs, under the one clip lock
	// this build already takes.
	if( firstNodeFrame != nullptr && !isRelative() )
	{
		const std::int64_t firstTick = m_timeMap.constBegin().key();
		const double nodeFrame = ( static_cast<double>( firstTick )
			- static_cast<double>( relStart.getTicks() ) ) * framesPerTick
			- static_cast<double>( frameOffsetInTick );
		if( nodeFrame > 0.0 )
		{
			// frames + 1 means "past the block's last frame": every knot,
			// including the block's end knot, still belongs to the pre-first
			// prefix. A node exactly ON the last frame keeps that frame on the
			// curve (ceil() == frames), so only the knots before it are replaced.
			const double first = std::ceil( nodeFrame );
			*firstNodeFrame = static_cast<f_cnt_t>(
				std::min( first, static_cast<double>( frames ) + 1.0 ) );
		}
	}

	// The block's own geometry travels with each knot call.
	// Knot 0 is the block's first sample, at its own position inside its tick.
	addRampKnot( ramp, relStart, 0, frameOffsetInTick, framesPerTick, preFirstValue, patternLengthTicks );

	// Then one PAIR of knots per tick boundary inside the block: the frame
	// before the boundary holds the value the curve had coming into it, the
	// boundary carries the value it takes going out. For a Discrete curve that
	// pair IS the step; for a Linear one it is two points on the same line. A
	// boundary landing exactly ON the block's last frame is written too - the
	// block's own end knot carries that frame's value, so the frame before it
	// still needs the value coming in or the step smears back over it.
	for( int tick = 1; ; ++tick )
	{
		const double knotFrame = tick * framesPerTick - frameOffsetInTick;
		if( knotFrame > static_cast<double>( frames ) )
		{
			break;
		}
		// floor/ceil, not round: the frame just BEFORE the boundary carries the
		// value the curve had coming into it and the first frame ON or after it
		// carries the value it takes going out, so a Discrete curve's step
		// lands on the first sample that is past it - never a sample early.
		int before = static_cast<int>( std::floor( knotFrame ) );
		const int after = static_cast<int>( std::ceil( knotFrame ) );
		if( before == after )
		{
			// The boundary falls EXACTLY on a sample, so both knots would land on
			// that one frame and both would carry the value the curve takes going
			// OUT - leaving the ramp to interpolate into the step over the frames
			// before it. The frame just before it holds the value coming in.
			before = after - 1;
		}
		// The sample before the boundary is any frame past the block's own first
		// knot, which already carries the value coming in - frame 0 is that knot,
		// so it is the one frame that must not be written twice.
		if( before > 0 )
		{
			addRampKnot( ramp, relStart, before, frameOffsetInTick, framesPerTick, preFirstValue, patternLengthTicks );
		}
		if( after > 0 && after < static_cast<int>( frames ) )
		{
			addRampKnot( ramp, relStart, after, frameOffsetInTick, framesPerTick, preFirstValue, patternLengthTicks );
		}
	}

	// ...and the block's end, so the samples after the last boundary
	// interpolate to where the curve actually is when the block runs out,
	// instead of holding the last boundary's value.
	addRampKnot( ramp, relStart, static_cast<int>( frames ), frameOffsetInTick, framesPerTick, preFirstValue, patternLengthTicks );
}


float *AutomationClip::valuesAfter( const TimePos & _time, std::int64_t firstOffset, std::size_t count ) const
{
	QMutexLocker m(&m_clipMutex);

	timeMap::const_iterator v = m_timeMap.lowerBound(_time);
	if (v == m_timeMap.end()) { return nullptr; }

	auto const nv = std::next(v);

	if (nv == m_timeMap.end() || firstOffset < 0 || count == 0)
	{
		return nullptr;
	}

	const std::int64_t tickSpan = static_cast<std::int64_t>(POS(nv)) - POS(v);
	if (tickSpan <= 0 || firstOffset > tickSpan
		|| static_cast<std::uint64_t>(count) > static_cast<std::uint64_t>(tickSpan - firstOffset)
		|| count > std::numeric_limits<std::size_t>::max() / sizeof(float))
	{
		return nullptr;
	}

	auto ret = new float[count];

	for( std::size_t i = 0; i < count; i++ )
	{
		ret[i] = valueAt(v, firstOffset + static_cast<std::int64_t>(i));
	}

	return ret;
}




// flipY / flipX, and the 0.5.0 range edits (shapes, transform, thinning): AutomationClipTransforms.cpp.




void AutomationClip::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	QMutexLocker m(&m_clipMutex);

	_this.setAttribute( "pos", startPosition() );
	_this.setAttribute( "len", length() );
	_this.setAttribute( "name", name() );
	_this.setAttribute( "prog", QString::number( static_cast<int>(progressionType()) ) );
	_this.setAttribute( "tens", QString::number( getTension() ) );
	if (isRelative()) { _this.setAttribute("relative", 1); }  // ED-199, only when set
	_this.setAttribute( "mute", QString::number( isMuted() ) );
	_this.setAttribute("off", startTimeOffset());
	_this.setAttribute("autoresize", QString::number(getAutoResize()));
	// Sample-accurate automation (feature row 9, R1.2): written ONLY when it was set
	// explicitly - "1" exactly as before, "0" for an explicit off - so a clip that never
	// asked serialises exactly what it always did. loadSettings resets it to the default
	// on absence, which is what lets a journal checkpoint taken before the first edit
	// take it back.
	const RampSetting rampSetting = m_rampSetting.load(std::memory_order_relaxed);
	if( rampSetting != RampSetting::Default )
	{
		_this.setAttribute( "sample_accurate", QString::number( rampSetting == RampSetting::On ? 1 : 0 ) );
	}

	if (const auto& c = color())
	{
		_this.setAttribute("color", c->name());
	}

	for( timeMap::const_iterator it = m_timeMap.begin();
						it != m_timeMap.end(); ++it )
	{
		QDomElement element = _doc.createElement( "time" );
		element.setAttribute("pos", POS(it));
		element.setAttribute("value", INVAL(it));
		element.setAttribute("outValue", OUTVAL(it));
		element.setAttribute("inTan", INTAN(it));
		element.setAttribute("outTan", OUTTAN(it));
		element.setAttribute("lockedTan", static_cast<int>(LOCKEDTAN(it)));
		it.value().saveCurve(element);
		_this.appendChild( element );
	}

	for (const auto& object : m_objects)
	{
		if (object)
		{
			QDomElement element = _doc.createElement( "object" );
			element.setAttribute("id", ProjectJournal::idToWrite(object->id()));  // WF-033: exact in an undo snapshot
			_this.appendChild(element);
		}
	}
}




void AutomationClip::loadSettings( const QDomElement & _this )
{
	QMutexLocker m(&m_clipMutex);

	// Legacy compatibility: Previously tangents were not stored in
	// the project file. So if any node doesn't have tangent information
	// we will generate the tangents
	bool shouldGenerateTangents = false;

	// The saved <object> list is authoritative: replace the live targets and stale
	// resolve ids instead of appending to them (undo/redo restore path).
	clearObjects();
	m_idsToResolve.clear();
	clear();

	movePosition( _this.attribute( "pos" ).toInt() );
	setRelative(_this.attribute("relative", "0").toInt() != 0);
	setName( _this.attribute( "name" ) );
	setProgressionType( static_cast<ProgressionType>( _this.attribute(
							"prog" ).toInt() ) );
	setTension( _this.attribute( "tens" ) );
	setMuted(_this.attribute( "mute", QString::number( false ) ).toInt() );
	setAutoResize(_this.attribute("autoresize", "1").toInt());
	setStartTimeOffset(_this.attribute("off").toInt());
	// Sample-accurate automation (feature row 9). RESET on absence, not left as
	// it was: the flag is written only when it is on, so a checkpoint's saved
	// state (which omits it) has to be able to turn it back off. Without this
	// line control.undo could not take the first automation.ramp_set back.
	setRampSetting( !_this.hasAttribute( "sample_accurate" ) ? RampSetting::Default
		: _this.attribute( "sample_accurate" ).toInt() != 0 ? RampSetting::On : RampSetting::Off );

	for( QDomNode node = _this.firstChild(); !node.isNull();
						node = node.nextSibling() )
	{
		QDomElement element = node.toElement();
		if( element.isNull()  )
		{
			continue;
		}
		if( element.tagName() == "time" )
		{
			int timeMapPos = element.attribute("pos").toInt();
			float timeMapInValue = LocaleHelper::toFloat(element.attribute("value"));
			float timeMapOutValue = LocaleHelper::toFloat(element.attribute("outValue"));

			m_timeMap[timeMapPos] = AutomationNode(this, timeMapInValue, timeMapOutValue, timeMapPos);
			m_timeMap[timeMapPos].loadCurve(element);

			// Load tangents if there is information about it (it's enough to check for either inTan or outTan)
			if (element.hasAttribute("inTan"))
			{
				float inTan = LocaleHelper::toFloat(element.attribute("inTan"));
				float outTan = LocaleHelper::toFloat(element.attribute("outTan"));
				bool lockedTan = static_cast<bool>(element.attribute("lockedTan", "0").toInt());

				m_timeMap[timeMapPos].setInTangent(inTan);
				m_timeMap[timeMapPos].setOutTangent(outTan);
				m_timeMap[timeMapPos].setLockedTangents(lockedTan);
			}
			else
			{
				shouldGenerateTangents = true;
			}
		}
		else if( element.tagName() == "object" )
		{
			m_idsToResolve.push_back(element.attribute("id").toInt());
		}
	}
	
	if (_this.hasAttribute("color"))
	{
		setColor(QColor{_this.attribute("color")});
	}

	int len = _this.attribute( "len" ).toInt();
	if( len <= 0 )
	{
		// TODO: Handle with an upgrade method
		updateLength();
	}
	else
	{
		changeLength( len );
	}

	if (shouldGenerateTangents) { generateTangents(); }
}




QString AutomationClip::name() const
{
	QMutexLocker m(&m_clipMutex);

	if( !Clip::name().isEmpty() )
	{
		return Clip::name();
	}
	if (!m_objects.empty() && m_objects.front() != nullptr)
	{
		return m_objects.front()->fullDisplayName();
	}
	return tr( "Drag a control while pressing <%1>" ).arg(UI_COPY_KEY);
}




gui::ClipView * AutomationClip::createView( gui::TrackView * _tv )
{
	QMutexLocker m(&m_clipMutex);

	return new gui::AutomationClipView( this, _tv );
}





bool AutomationClip::isAutomated( const AutomatableModel * _m )
{
	auto l = combineAllTracks();
	for (const auto track : l)
	{
		if (track->type() == Track::Type::Automation || track->type() == Track::Type::HiddenAutomation)
		{
			for (const auto& clip : track->getClips())
			{
				const auto a = dynamic_cast<const AutomationClip*>(clip);
				if( a && a->hasAutomation() )
				{
					for (const auto& object : a->m_objects)
					{
						if (object == _m)
						{
							return true;
						}
					}
				}
			}
		}
	}
	return false;
}


/**
 * @brief returns a list of all the automation clips that are connected to a specific model
 * @param _m the model we want to look for
 */
std::vector<AutomationClip *> AutomationClip::clipsForModel(const AutomatableModel* _m)
{
	std::vector<AutomationClip *> clips;
	auto l = combineAllTracks();

	// go through all tracks...
	for (const auto track : l)
	{
		// we want only automation tracks...
		if (track->type() == Track::Type::Automation || track->type() == Track::Type::HiddenAutomation )
		{
			// go through all the clips...
			for (const auto& trackClip : track->getClips())
			{
				auto a = dynamic_cast<AutomationClip*>(trackClip);
				// check that the clip has automation
				if( a && a->hasAutomation() )
				{
					// now check is the clip is connected to the model we want by going through all the connections
					// of the clip
					bool has_object = false;
					for (const auto& object : a->m_objects)
					{
						if (object == _m)
						{
							has_object = true;
						}
					}
					// if the clips is connected to the model, add it to the list
					if (has_object) { clips.push_back(a); }
				}
			}
		}
	}
	return clips;
}



AutomationClip * AutomationClip::globalAutomationClip(
							AutomatableModel * _m )
{
	AutomationTrack * t = Engine::getSong()->globalAutomationTrack();
	for (const auto& clip : t->getClips())
	{
		auto a = dynamic_cast<AutomationClip*>(clip);
		if( a )
		{
			for (const auto& object : a->m_objects)
			{
				if (object == _m) { return a; }
			}
		}
	}

	auto a = new AutomationClip(t);
	a->addObject( _m, false );
	return a;
}




void AutomationClip::resolveAllIDs()
{
	auto l = combineAllTracks();
	for (const auto& track : l)
	{
		if (track->type() == Track::Type::Automation || track->type() == Track::Type::HiddenAutomation)
		{
			for (const auto& clip : track->getClips())
			{
				auto a = dynamic_cast<AutomationClip*>(clip);
				if( a )
				{
					for (const auto& id : a->m_idsToResolve)
					{
						JournallingObject* o = Engine::projectJournal()->journallingObject(id);
						if( o && dynamic_cast<AutomatableModel *>( o ) )
						{
							a->addObject( dynamic_cast<AutomatableModel *>( o ), false );
						}
						else
						{
							// FIXME: Remove this block once the automation system gets fixed
							// This is a temporary fix for https://github.com/LMMS/lmms/issues/3781
							o = Engine::projectJournal()->journallingObject(ProjectJournal::idFromSave(id));
							if( o && dynamic_cast<AutomatableModel *>( o ) )
							{
								a->addObject( dynamic_cast<AutomatableModel *>( o ), false );
							}
							else
							{
								// FIXME: Remove this block once the automation system gets fixed
								// This is a temporary fix for https://github.com/LMMS/lmms/issues/4781
								o = Engine::projectJournal()->journallingObject(ProjectJournal::idToSave(id));
								if( o && dynamic_cast<AutomatableModel *>( o ) )
								{
									a->addObject( dynamic_cast<AutomatableModel *>( o ), false );
								}
							}
						}
					}
					a->m_idsToResolve.clear();
					a->dataChanged();
				}
			}
		}
	}
}




void AutomationClip::clear()
{
	QMutexLocker m(&m_clipMutex);

	m_timeMap.clear();

	emit dataChanged();
}




void AutomationClip::objectDestroyed( jo_id_t _id )
{
	QMutexLocker m(&m_clipMutex);

	// TODO: distict between temporary removal (e.g. LADSPA controls
	// when switching samplerate) and real deletions because in the latter
	// case we had to remove ourselves if we're the global automation
	// clip of the destroyed object
	m_idsToResolve.push_back(_id);

	for (auto objIt = m_objects.begin(); objIt != m_objects.end(); objIt++)
	{
		Q_ASSERT( !(*objIt).isNull() );
		if( (*objIt)->id() == _id )
		{
			//Assign to objIt so that this loop work even break; is removed.
			objIt = m_objects.erase( objIt );
			break;
		}
	}
	publishLiveTarget();

	emit dataChanged();
}




void AutomationClip::cleanObjects()
{
	QMutexLocker m(&m_clipMutex);

	for( objectVector::iterator it = m_objects.begin(); it != m_objects.end(); )
	{
		if( *it )
		{
			++it;
		}
		else
		{
			it = m_objects.erase( it );
		}
	}
	publishLiveTarget();
}




void AutomationClip::generateTangents()
{
	generateTangents(m_timeMap.begin(), m_timeMap.size());
}




// We have two tangents, one for the left side of the node and one for the right side
// of the node (in case we have discrete value jumps in the middle of a curve).
// If the inValue and outValue of a node are the same, consequently the inTangent and
// outTangent values of the node will be the same too.
void AutomationClip::generateTangents(timeMap::iterator it, int numToGenerate)
{
	QMutexLocker m(&m_clipMutex);

	for (int i = 0; i < numToGenerate && it != m_timeMap.end(); ++i, ++it)
	{
		// Skip the node if it has locked tangents (were manually edited)
		if (LOCKEDTAN(it))
		{
			continue;
		}

		auto const nit = std::next(it);

		if (nit == m_timeMap.end())
		{
			// Previously, the last value's tangent was always set to 0. That logic was kept for both tangents
			// of the last node
			it.value().setInTangent(0);
			it.value().setOutTangent(0);
		}
		else if (it == m_timeMap.begin())
		{
			// On the first node there's no curve behind it, so we will only calculate the outTangent
			// and inTangent will be set to 0.
			float tangent = (INVAL(nit) - OUTVAL(it)) / (POS(nit) - POS(it));
			it.value().setInTangent(0);
			it.value().setOutTangent(tangent);
		}
		else
		{
			// When we are in a node that is in the middle of two other nodes, we need to check if we
			// have a discrete jump at this node. If we do not, then we can calculate the tangents normally.
			// If we do have a discrete jump, then we have to calculate the tangents differently for each side
			// of the curve.
			// TODO: This behavior means that a very small difference between the inValue and outValue can
			// result in a big change in the curve. In the future, allowing the user to manually adjust
			// the tangents would be better.

			auto const pit = std::prev(it);

			if (OFFSET(it) == 0)
			{
				float inTangent = (INVAL(nit) - OUTVAL(pit)) / (POS(nit) - POS(pit));
				it.value().setInTangent(inTangent);
				// inTangent == outTangent in this case
				it.value().setOutTangent(inTangent);
			}
			else
			{
				// Calculate the left side of the curve
				float inTangent = (INVAL(it) - OUTVAL(pit)) / (POS(it) - POS(pit));
				// Calculate the right side of the curve
				float outTangent = (INVAL(nit) - OUTVAL(it)) / (POS(nit) - POS(it));
				it.value().setInTangent(inTangent);
				it.value().setOutTangent(outTangent);
			}
		}
	}
}

std::vector<Track*> AutomationClip::combineAllTracks()
{
	std::vector<Track*> combinedTrackList;

	auto& songTracks = Engine::getSong()->tracks();
	auto& patternStoreTracks = Engine::patternStore()->tracks();

	combinedTrackList.insert(combinedTrackList.end(), songTracks.begin(), songTracks.end());
	combinedTrackList.insert(combinedTrackList.end(), patternStoreTracks.begin(), patternStoreTracks.end());
	combinedTrackList.push_back(Engine::getSong()->globalAutomationTrack());

	return combinedTrackList;
}

} // namespace lmms
