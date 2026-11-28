/*
 * ControlRuneLinkRules.h - the pure rules behind the control-surface gaps the Rune engine
 *                          link found (Q050-521): solo reported apart from mute, the
 *                          arrangement loop's range, a clip moved to another track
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

#ifndef LMMS_CONTROL_RUNE_LINK_RULES_H
#define LMMS_CONTROL_RUNE_LINK_RULES_H

#include <cstdint>

#include <QString>

namespace lmms::control::runelink
{

/*! What a track's mute state means while a solo may be in force.
 *
 *  The engine's solo (Track::toggleSolo) is written THROUGH the mute model: soloing a track
 *  unmutes it, mutes every other track it governs, and keeps each track's own mute in
 *  Track::m_mutedBeforeSolo (captured when the first solo starts, saved as `mutedBeforeSolo`)
 *  to put back when the last solo ends. So while a solo is active `muted` answers "is it
 *  silent now", not "did the user mute it", and a front end cannot draw a mute button from it.
 *
 *  - mutedBySolo: the track is silent BECAUSE of another track's solo - a solo is active, this
 *    track is not the soloed one, the solo action governs it, and it is muted now. A track the
 *    user unmuted during the solo is audible, so it is not muted by the solo.
 *  - mutedOwn: the mute the track goes back to when the solo ends - mutedBeforeSolo while a
 *    governing solo is active (the soloed track included: it is unmuted for the solo and gets
 *    its own mute back after), otherwise the mute itself.
 *
 *  \p followsSolo is false for a track the solo action leaves alone (an automation track,
 *  unless the legacy solo behaviour is on - Track::toggleSolo's own exception). */
struct SoloReport
{
	bool mutedBySolo = false;
	bool mutedOwn = false;
};

inline SoloReport soloReport(bool soloActive, bool soloed, bool followsSolo, bool muted, bool mutedBeforeSolo)
{
	if (!soloActive || !followsSolo) { return SoloReport{false, muted}; }
	return SoloReport{!soloed && muted, mutedBeforeSolo};
}

/*! The arrangement loop's range, validated BEFORE anything is written: empty when [start, end) is
 *  a usable loop, otherwise the refusal's message. Timeline::setLoopPoints would silently swap an
 *  inverted pair and accept an empty one; the control surface refuses both instead, so a caller's
 *  mistake never becomes a loop it did not ask for. */
inline QString loopRangeProblem(std::int64_t start, std::int64_t end, std::int64_t maxTicks)
{
	if (start < 0) { return QStringLiteral("'start_ticks' must not be negative"); }
	if (end <= start)
	{
		return QStringLiteral("'end_ticks' (%1) must be past 'start_ticks' (%2): an empty or inverted loop is "
			"refused rather than swapped").arg(end).arg(start);
	}
	if (end > maxTicks) { return QStringLiteral("'end_ticks' is past the end of the timeline"); }
	return QString();
}

/*! A clip may move to a track of the SAME type only - the rule the song editor's own drag between
 *  tracks applies (TrackContentWidget::canPasteSelection): a clip is the class its track's
 *  createClip() builds, so a MIDI clip on a sample track would be nothing either could play. */
template<typename TrackType>
bool clipMoveCompatible(TrackType from, TrackType to)
{
	return from == to;
}

} // namespace lmms::control::runelink

#endif // LMMS_CONTROL_RUNE_LINK_RULES_H
