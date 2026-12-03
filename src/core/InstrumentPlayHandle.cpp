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
	auto nphv = NotePlayHandle::nphsOfInstrumentTrack(instrumentTrack, true);

	bool nphsLeft;
	do
	{
		nphsLeft = false;
		for (const auto& handle : nphv)
		{
			if (handle->state() != ThreadableJob::ProcessingState::Done && !handle->isFinished())
			{
				nphsLeft = true;
				const_cast<NotePlayHandle*>(handle)->process();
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
