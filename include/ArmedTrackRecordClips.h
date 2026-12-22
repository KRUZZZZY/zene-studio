/*
 * ArmedTrackRecordClips.h - a record-armed sample track records into a clip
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

#ifndef LMMS_ARMED_TRACK_RECORD_CLIPS_H
#define LMMS_ARMED_TRACK_RECORD_CLIPS_H

#include "lmms_export.h"

namespace lmms
{

class Song;
class TimePos;

namespace armedtrack
{

/*! A sample track the user armed (the track's arm button, track.set_arm) is asked to record a take
 *  when the transport records. The route capture writes a WAV; the take the user expects is a clip
 *  on the track. Called on the main thread as a record pass starts: every armed sample track that
 *  has no clip armed to record gets a new one at @a start, armed through the same SampleClip record
 *  path that "Record into this clip" uses, so the take lands in it when the transport stops.
 *  One undo step takes the new clip back. Returns how many clips it made. */
LMMS_EXPORT int prepareRecordClips(Song* song, const TimePos& start);

} // namespace armedtrack

} // namespace lmms

#endif // LMMS_ARMED_TRACK_RECORD_CLIPS_H
