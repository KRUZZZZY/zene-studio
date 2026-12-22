/*
 * Timeline.h
 *
 * Copyright (c) 2023 Dominic Clark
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

#ifndef LMMS_TIMELINE_H
#define LMMS_TIMELINE_H

#include <QObject>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "AudioEngine.h"
#include "Engine.h"
#include "JournallingObject.h"
#include "TimePos.h"

namespace lmms {

class Timeline : public QObject, public JournallingObject
{
	Q_OBJECT

public:
	enum class StopBehaviour
	{
		BackToZero,
		BackToStart,
		KeepPosition
	};

	auto pos() const -> const TimePos& { return m_pos; }

	auto ticks() const -> tick_t { return m_pos.getTicks(); }

	//! Forcefully sets the current ticks, resets the frame offset, and sets the elapsed seconds from the tempo
	//! map's tick-to-seconds conversion - the time the map's own integration gives at that tick, not one
	//! frame-per-tick rate over the whole song. Without an active map that conversion is the single global
	//! rate this class has always used.
	//! Unless `jumped` is passed as false, this function will emit the `positionJumped` signal to allow other widgets to update accordingly.
	void setTicks(tick_t ticks, bool jumped = true)
	{
		m_pos.setTicks(ticks);
		m_frameOffset = 0;
		publishPlayHead();
		m_elapsedSeconds = elapsedSecondsFor(ticks);
		if (jumped) { emit positionJumped(); }
		emit positionChanged();
	}

	//! Advances the current timeline position by a certain number of ticks, integrating the tempo map: with an
	//! ACTIVE map the elapsed time becomes the map's own value at the tick reached, so a tempo change crossed
	//! by this advance (one block's worth of ticks, Song::process) is integrated instead of being applied at the
	//! rate the block started with. Without an active map the elapsed time grows by this advance at the single
	//! global rate, exactly as it always has.
	//!
	//! The frame offset still belongs to the tick left behind, so playHead() keeps the pair published before this
	//! call until setFrameOffset() gives the new tick its offset (Song::processNextBuffer does, on the next line).
	void incrementTicks(tick_t increment)
	{
		m_pos.setTicks(ticks() + increment);
		m_elapsedSeconds = advancedElapsedSeconds(increment);
		emit positionChanged();
	}

	auto frameOffset() const -> float { return m_frameOffset; }
	void setFrameOffset(const float frame) { m_frameOffset = frame; publishPlayHead(); }

	//! The tick and the frame offset inside it, as they were published TOGETHER.
	struct PlayHead
	{
		tick_t ticks = 0;
		float frameOffset = 0;
	};
	/*! The play head for a reader on another thread (the control surface's telemetry). ticks() and frameOffset()
	 *  are two fields the audio thread writes one after the other: a reader between the two writes paired the
	 *  NEW tick with the offset the OLD tick had reached - up to a whole tick ahead - and its next read went
	 *  backwards. This is one atomic word, so the pair is always one the engine really was at. */
	auto playHead() const noexcept -> PlayHead
	{
		const std::uint64_t word = m_playHead.load(std::memory_order_relaxed);
		const auto offsetBits = static_cast<std::uint32_t>(word);
		PlayHead head;
		head.ticks = static_cast<tick_t>(static_cast<std::uint32_t>(word >> 32));
		std::memcpy(&head.frameOffset, &offsetBits, sizeof(offsetBits));
		return head;
	}

	auto loopBegin() const -> TimePos { return m_loopBegin; }
	auto loopEnd() const -> TimePos { return m_loopEnd; }
	auto loopEnabled() const -> bool { return m_loopEnabled; }

	void setLoopBegin(TimePos begin);
	void setLoopEnd(TimePos end);
	void setLoopPoints(TimePos begin, TimePos end);
	void setLoopEnabled(bool enabled);

	// ---- punch in/out (0.3.0) ---------------------------------------------
	/*! A punch region is a tick range on the transport. While it is ARMED,
	 *  capture is gated to it: only material whose transport position falls in
	 *  [punchBegin, punchEnd) is captured, and a take armed outside the region
	 *  captures nothing. This is the ENGINE half of the feature
	 *  (docs/CLIP-CAPTURE-DESIGN.md slice B, which names the timeline as the
	 *  natural host for a punch range): the range is project state - it is
	 *  written with the timeline and survives a save/load - and
	 *  punchCapturesAt() is the one predicate the capture path consults.
	 *
	 *  0.5.0 (engine audit E3): the gate is wired - SampleRecordHandle records
	 *  silence for a period outside the armed region (kept in place, so the
	 *  take stays aligned to its clip) and the piano roll records no note
	 *  started outside it. Drivable through transport.punch_set / punch_clear /
	 *  punch_get_state. */
	auto punchBegin() const -> tick_t { return m_punchBegin; }
	auto punchEnd() const -> tick_t { return m_punchEnd; }
	auto punchEnabled() const -> bool { return m_punchEnabled; }
	//! True while an armed region covers at least one tick: the gate is live.
	bool punchArmed() const { return m_punchEnabled && m_punchEnd > m_punchBegin; }
	//! THE GATE. True when \a ticks is inside an ARMED region; false otherwise
	//! (unarmed, empty, or outside). Deliberately a pure function of the range
	//! so it can be asserted without an audio device.
	bool punchCapturesAt(tick_t ticks) const;
	//! True when the region is worth writing: armed, or holding a non-empty
	//! range. False for a timeline that has never punched, which is what keeps
	//! such a project's saved bytes identical to what it has always had.
	//!
	//! "Never punched" is the pristine default and ONLY that: disarmed, with
	//! both endpoints on the origin. tick_t is signed (LmmsTypes.h) and both
	//! writers install whatever range they are handed - setPunchRange from the
	//! GUI or a command, loadSettings verbatim from the file - so asking `> 0`
	//! per endpoint answered "default" for a region that lies at or before the
	//! origin ([-10, 0), the range a file carrying punch0pos="-10" produces).
	//! saveSettings then dropped a region the timeline still held, and
	//! clearPunch() - whose early return is correct only for the pristine
	//! default - left it in place, so such a region neither round-tripped nor
	//! could be taken back off (BUGS new-p8-245).
	bool shouldPersistPunch() const
	{
		return m_punchEnabled || m_punchBegin != 0 || m_punchEnd != 0;
	}
	//! Sets the range (normalised, as setLoopPoints is), keeping the arm flag.
	void setPunchRange(tick_t begin, tick_t end);
	void setPunchEnabled(bool enabled);
	//! Disarm and forget the region: the state a project that never punched has.
	void clearPunch();

	auto playStartPosition() const -> TimePos { return m_playStartPosition; }
	auto stopBehaviour() const -> StopBehaviour { return m_stopBehaviour; }

	void setPlayStartPosition(TimePos position) { m_playStartPosition = position; }
	void setStopBehaviour(StopBehaviour behaviour);

	auto getElapsedSeconds() const -> double { return m_elapsedSeconds + frameOffset() / Engine::audioEngine()->outputSampleRate(); }

	auto nodeName() const -> QString override { return "timeline"; }

signals:
	void loopPointsChanged();
	void loopEnabledChanged(bool enabled);
	void punchChanged();
	void stopBehaviourChanged(lmms::Timeline::StopBehaviour behaviour);
	void positionChanged();
	void positionJumped();

protected:
	void saveSettings(QDomDocument& doc, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;

private:
	/*! Seconds from tick 0 to \a ticks for setTicks(): the tempo map's own
	 *  integration when the song carries an ACTIVE map, and this class's single
	 *  global rate - byte for byte the arithmetic setTicks() has always used -
	 *  when it does not. Defined in src/core/Timeline.cpp, where the map behind
	 *  the song is reachable. Allocation-free, lock-free and bounded: setTicks()
	 *  is reached from the render thread (Song::enforceLoop wraps the loop there). */
	double elapsedSecondsFor(tick_t ticks) const;

	/*! The same, one advance later: seconds at the tick just reached, from the map
	 *  when it is active (so a change crossed by \a increment is integrated), and
	 *  otherwise this class's own accumulation - `m_elapsedSeconds` plus
	 *  \a increment at the single global rate, unchanged. Called from
	 *  incrementTicks(), which Song::process runs on the RENDER thread once per
	 *  block that completes a tick, so it obeys the same rules as above. */
	double advancedElapsedSeconds(tick_t increment) const;

	TimePos m_loopBegin = TimePos{0};
	TimePos m_loopEnd = TimePos{DefaultTicksPerBar};
	bool m_loopEnabled = false;
	// Punch in/out. Default: no region (begin == end == 0) and disarmed, so a
	// timeline that has never punched writes no punch attributes at all.
	tick_t m_punchBegin = 0;
	tick_t m_punchEnd = 0;
	bool m_punchEnabled = false;
	TimePos m_pos = TimePos{0};

	float m_frameOffset = 0;
	//! (ticks << 32) | the frame offset's bits: playHead(). One relaxed store, no lock (the realtime rule).
	std::atomic<std::uint64_t> m_playHead{0};

	void publishPlayHead() noexcept
	{
		std::uint32_t offsetBits = 0;
		std::memcpy(&offsetBits, &m_frameOffset, sizeof(offsetBits));
		m_playHead.store((static_cast<std::uint64_t>(static_cast<std::uint32_t>(m_pos.getTicks())) << 32) | offsetBits,
			std::memory_order_relaxed);
	}

	double m_elapsedSeconds = 0;

	StopBehaviour m_stopBehaviour = StopBehaviour::BackToStart;
	TimePos m_playStartPosition = TimePos{-1};
};

} // namespace lmms

#endif // LMMS_TIMELINE_H
