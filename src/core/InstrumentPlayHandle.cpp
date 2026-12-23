/*
 * InstrumentPlayHandle.cpp - play-handle for driving an instrument
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include "InstrumentPlayHandle.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Engine.h"
#include "AudioEngine.h"
#include "NotePlayHandle.h"

namespace lmms
{


InstrumentPlayHandle::InstrumentPlayHandle(Instrument * instrument, InstrumentTrack* instrumentTrack) :
	PlayHandle(Type::InstrumentPlayHandle),
	m_instrument(instrument),
	m_instrumentTrack(instrumentTrack)
{
	setAudioBusHandle(instrumentTrack->audioBusHandle());
}

void InstrumentPlayHandle::play(std::span<SampleFrame> buffer)
{
	InstrumentTrack * instrumentTrack = m_instrument->instrumentTrack();

	// Q050-359: the track is swapping instruments and keeps another one's stream; this one waits (silent) for
	// the swap's outcome, so the track's effect chain is never processed by two streams at once.
	if (instrumentTrack->suspendsStreamOf(m_instrument)) { return; }

	// ensure that all our nph's have been processed first
	// cluster new-p12-95: walk the engine's play handles in place instead of
	// collecting this track's into a QList. Collecting allocated (and freed)
	// on this per-period audio path whenever a note was sounding. The count
	// is taken once, as the collection was: a handle that joins the list
	// while the notes are processed is next period's work (new handles queue
	// in the engine's staging list and join at the next period), and the
	// size re-check keeps a shrink from walking off the end. Const access,
	// so the walk never detaches the list. Membership is the collection's
	// with allPlayHandles=true: every note handle of this track, released
	// and child notes included, in play order.
	const PlayHandleList& playHandles = Engine::audioEngine()->playHandles();
	const int handleCount = static_cast<int>(playHandles.size());

	bool nphsLeft;
	do
	{
		nphsLeft = false;
		for (int i = 0; i < handleCount && i < static_cast<int>(playHandles.size()); ++i)
		{
			const auto handle = dynamic_cast<NotePlayHandle*>(playHandles[i]);
			if (handle == nullptr || handle->instrumentTrack() != instrumentTrack)
			{
				continue;
			}
			if (handle->state() != ThreadableJob::ProcessingState::Done && !handle->isFinished())
			{
				nphsLeft = true;
				handle->process();
			}
		}
	}
	while (nphsLeft);

	// Q050-074.1: timed after the notes above, which their own handles time, so nothing counts twice.
	const SynthesisLoad::Probe synthesis(synthesisLoad());
	m_instrument->play(buffer);

	// Process the audio buffer that the instrument has just worked on...
	instrumentTrack->processAudioBuffer(buffer.data(), buffer.size(), nullptr);
}

SynthesisLoad* InstrumentPlayHandle::synthesisLoad() noexcept
{
	return m_instrumentTrack != nullptr ? &m_instrumentTrack->synthesisLoad() : nullptr;
}

bool InstrumentPlayHandle::isFromTrack(const Track* track) const
{
	// By the recorded track, not through m_instrument: the instrument may be gone
	// before its track (PluginPortsMigrationTest deletes it first).
	// Q050-359: except for the stream a loading track retains - it is compared by address, never dereferenced.
	return m_instrumentTrack == track && !m_instrumentTrack->retainsStreamOf(m_instrument);
}


} // namespace lmms
