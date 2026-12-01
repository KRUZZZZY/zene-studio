/*
 * DawProjectApplyShared.h - the questions the DAWproject APPLIER asks before it
 *                           touches the session.
 *
 * src/core/DawProjectSession.cpp holds both conversions of feature row 37, and
 * this is the seam its apply half is split along, so gate 7's file-length cap
 * does not decide which documents this build can refuse. The pre-flight
 * questions belong together: they are the answers a refusal must have BEFORE
 * `song->clearAllTracks()`, because a refusal discovered afterwards replaces the
 * caller's tracks with none (cluster 5069).
 *
 * WHAT IS HERE. The type a model track names (`trackTypeFromName`), whether the
 * engine can create it at all (`trackTypeCreatable`), whether it owns clips
 * (`trackTypeHoldsClips`), and the two model-wide walks that ask those questions
 * of every track in one pass (`allTrackTypesCreatable`, `allClipsCreatable`).
 * The clip walk is Luna cluster new-p11-85: the reader keeps a <Clip> for
 * whichever track its lane names, and a folder or a neutral row cannot create
 * one at all (TrackFolder::createClip() returns null,
 * src/tracks/TrackFolder.cpp:209), so the clip used to disappear while the
 * import still answered true.
 *
 * It is an internal header (src/core, not include/) because nothing outside the
 * applier asks these questions, and everything in it is in the named
 * `applydetail` namespace rather than an anonymous one, so a caller in the
 * session file and a test that reaches the header share one definition.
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
 */
#ifndef LMMS_DAWPROJECT_APPLY_SHARED_H
#define LMMS_DAWPROJECT_APPLY_SHARED_H

#include <QString>

#include "DawProjectInterchange.h"
#include "Track.h"

namespace lmms
{
namespace interchange
{
namespace applydetail
{

//! The Track::Type a model track asks to be created as. The names are the
//! canonical lowercase ones control::trackTypeNameOf emits; the comparison is
//! case-insensitive so a hand-built model that spells one differently still
//! imports as the type it names rather than silently as an instrument.
inline Track::Type trackTypeFromName(const QString& typeName)
{
	const auto is = [&typeName](const char* name)
	{
		return typeName.compare(QLatin1String(name), Qt::CaseInsensitive) == 0;
	};
	if (is("pattern")) { return Track::Type::Pattern; }
	if (is("sample")) { return Track::Type::Sample; }
	if (is("automation")) { return Track::Type::Automation; }
	if (is("hidden_automation") || is("hiddenautomation"))
	{
		return Track::Type::HiddenAutomation;
	}
	if (is("folder")) { return Track::Type::Folder; }
	if (is("neutral")) { return Track::Type::Neutral; }
	if (is("video")) { return Track::Type::Video; }
	return Track::Type::Instrument;
}

/*! Whether the applier can make this type at all. Track::create's switch leaves
 *  Event and Video falling through to `default: break`, so a model asking for one
 *  of them can only be discovered as a REFUSAL - and a refusal discovered after
 *  the song has been cleared replaces the tracks with none. Asking first is the
 *  whole difference between a typed refusal and a half-replaced session. */
inline bool trackTypeCreatable(Track::Type type)
{
	return type != Track::Type::Video && type != Track::Type::Event;
}

//! Whether every track of @a model is a type the engine can create. False with
//! \\a error naming the first \\a typeName that is not.
inline bool allTrackTypesCreatable(const DawProjectModel& model, QString* error)
{
	for (const DawProjectTrack& entry : model.tracks)
	{
		if (trackTypeCreatable(trackTypeFromName(entry.typeName))) { continue; }
		if (error)
		{
			*error = QStringLiteral("the engine cannot create a '%1' track").arg(entry.typeName);
		}
		return false;
	}
	return true;
}

/*! Whether a track of @a type owns clips at all. TrackFolder::createClip() and
 *  NeutralTrack::createClip() return null (src/tracks/TrackFolder.cpp:209,
 *  src/tracks/NeutralTrack.cpp:51): a folder is a container for TRACKS and a
 *  neutral row is a placeholder, so neither can hold the clip a document gives
 *  it. Asking first is what keeps such a clip from being dropped without a
 *  word. */
inline bool trackTypeHoldsClips(Track::Type type)
{
	return type != Track::Type::Folder && type != Track::Type::Neutral;
}

//! Whether every clip of @a model has a track that can hold it. False with
//! \\a error naming the first track that cannot - the same pre-flight question
//! allTrackTypesCreatable() asks about types, asked about clips, because the
//! reader keeps a <Clip> for whichever track its lane names and a track whose
//! createClip() returns null would otherwise lose it silently.
inline bool allClipsCreatable(const DawProjectModel& model, QString* error)
{
	for (const DawProjectTrack& entry : model.tracks)
	{
		if (entry.clips.isEmpty() || trackTypeHoldsClips(trackTypeFromName(entry.typeName)))
		{
			continue;
		}
		if (error)
		{
			const QString count = QString::number(entry.clips.size());
			*error = entry.name.isEmpty()
				? QStringLiteral("a '%1' track holds no clips, so the %2 clip(s) the file gives it "
					"cannot be imported").arg(entry.typeName, count)
				: QStringLiteral("a '%1' track ('%2') holds no clips, so the %3 clip(s) the file "
					"gives it cannot be imported").arg(entry.typeName, entry.name, count);
		}
		return false;
	}
	return true;
}

} // namespace applydetail
} // namespace interchange
} // namespace lmms

#endif // LMMS_DAWPROJECT_APPLY_SHARED_H
