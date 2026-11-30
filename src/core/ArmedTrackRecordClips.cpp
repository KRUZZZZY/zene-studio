/*
 * ArmedTrackRecordClips.cpp - a record-armed sample track records into a clip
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

#include "ArmedTrackRecordClips.h"

#include <algorithm>

#include <QVector>

#include "ControlEdit.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "Song.h"
#include "Track.h"

namespace lmms::armedtrack
{

namespace
{

//! True when one of @a track's clips is already armed to record: the user chose where the take goes.
bool holdsRecordClip(const Track& track)
{
	const auto& clips = track.getClips();
	return std::any_of(clips.begin(), clips.end(), [](const Clip* clip) {
		const auto* audio = dynamic_cast<const SampleClip*>(clip);
		return audio != nullptr && audio->isRecord();
	});
}

//! An armed, unfrozen sample track with no clip of its own armed: the track the take has nowhere to land on yet.
//! A frozen track plays its freeze take, not its clips, so a clip there would record a take nobody hears.
bool needsRecordClip(const Track& track)
{
	return track.type() == Track::Type::Sample && !track.isFrozen() && control::trackRecordArmed(&track)
		&& !holdsRecordClip(track);
}

//! Make the clip at @a start on @a track and arm it to record the input channel the track's route selected.
//! The track's journalling is held off meanwhile: the pass checkpoints every track it touches once, as one step.
bool addArmedClip(Track& track, const TimePos& start)
{
	track.saveJournallingState(false);
	auto* clip = dynamic_cast<SampleClip*>(track.createClip(start));
	if (clip != nullptr)
	{
		clip->changeLength(TimePos::ticksPerBar());  // visible while the take runs; the take sets the real length
		clip->setRecordInputChannel(control::trackRecordInputChannel(&track));
		clip->setRecord(true);
	}
	track.restoreJournallingState();
	return clip != nullptr;
}

//! The song's tracks that need a clip for this pass.
QVector<Track*> tracksNeedingClip(const Song& song)
{
	QVector<Track*> wanted;
	for (Track* track : song.tracks())
	{
		if (track != nullptr && needsRecordClip(*track)) { wanted.append(track); }
	}
	return wanted;
}

//! One checkpoint for every track in @a tracks, taken before any clip exists: one undo takes the whole pass back.
void checkpointTogether(const QVector<Track*>& tracks)
{
	QVector<JournallingObject*> objects;
	for (Track* track : tracks)
	{
		if (track->isJournalling()) { objects.append(track); }
	}
	if (!objects.isEmpty()) { Engine::projectJournal()->addJournalCheckPoint(objects); }
}

} // namespace

int prepareRecordClips(Song* song, const TimePos& start)
{
	if (song == nullptr) { return 0; }
	const QVector<Track*> wanted = tracksNeedingClip(*song);
	checkpointTogether(wanted);
	int made = 0;
	for (Track* track : wanted)
	{
		if (addArmedClip(*track, start)) { ++made; }
	}
	return made;
}

} // namespace lmms::armedtrack
