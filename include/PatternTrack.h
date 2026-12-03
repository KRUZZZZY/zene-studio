/*
 * PatternTrack.h - a track representing a pattern in the PatternStore
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_PATTERN_TRACK_H
#define LMMS_PATTERN_TRACK_H

#include <QMap>

#include <optional>

#include "Track.h"

namespace lmms
{

class TrackContainer;

namespace gui
{

class PatternTrackView;

} // namespace gui


/*! Track type used in the Song (Editor) to reference a pattern in the PatternStore */
class LMMS_EXPORT PatternTrack : public Track
{
	Q_OBJECT
public:
	PatternTrack(TrackContainer* tc);
	~PatternTrack() override;

	bool play( const TimePos & _start, const f_cnt_t _frames,

						const f_cnt_t _frame_base, int _clip_num = -1 ) override;
	gui::TrackView * createView( gui::TrackContainerView* tcv ) override;
	Clip* createClip(const TimePos & pos) override;

	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings( const QDomElement & _this ) override;

	static PatternTrack* findPatternTrack(int pattern_num);
	static void swapPatternTracks(Track* track1, Track* track2);

	/*! This track's pattern number, or std::nullopt when the registry holds none.
	 *
	 * 0 is a pattern number - the FIRST one - so it cannot also mean "no
	 * pattern". Every caller that acts on the number (plays it, edits it,
	 * renumbers the registry, saves the pattern store, swaps two tracks) asks
	 * this first and does nothing when the answer is nullopt; cluster 5212 is
	 * the bug that answered 0 instead and made those callers act on pattern
	 * zero.
	 *
	 * A READ, and only a read, for the reason patternIndex() states.
	 */
	std::optional<int> patternNumber()
	{
		const infoMap::const_iterator it = s_infoMap.constFind(this);
		return it == s_infoMap.constEnd() ? std::nullopt : std::optional<int>(*it);
	}

	/*! This track's pattern number, or 0 if it has none.
	 *
	 * Kept for the int callers that only measure a LIVE track's pattern through
	 * a clip (a pattern clip view's length, a clip's own index): they cannot
	 * receive nullopt, and 0 keeps their arithmetic in range. Anything that
	 * ACTS on the number asks patternNumber() first - 0 is pattern zero.
	 *
	 * A READ, and only a read: QMap::operator[] would INSERT a zero for a key
	 * that is absent, and an entry fabricated here is not cosmetic. The
	 * constructor derives the next pattern number from s_infoMap.size(), so a
	 * ghost entry for a track that was never registered (or for one that is
	 * already being destroyed) makes the NEXT track take the wrong number,
	 * overwrite the ghost's slot, and leave an index with no track. The
	 * pattern combobox then looks that index up, gets nullptr, and dereferences
	 * it (SIGSEGV, measured in docs/CONTROL-UNDO-CONNECTION-DROP.md). Only the
	 * constructor may create an entry, and only the destructor may erase one.
	 */
	int patternIndex()
	{
		return s_infoMap.value(this);
	}

#ifdef LMMS_TESTING
	/*! Drops this track's registry entry: the state the destructor leaves behind
	 * for the rest of its own destruction (s_infoMap.remove() runs before ~Track
	 * announces the track, see docs/CONTROL-UNDO-CONNECTION-DROP.md). A test
	 * stands in that window with it; a shipping build does not compile it. */
	static void forgetPatternNumberForTest(PatternTrack* track) { s_infoMap.remove(track); }
#endif

	bool automationDisabled( Track * _track )
	{
		return( m_disabledTracks.contains( _track ) );
	}
	void disableAutomation( Track * _track )
	{
		m_disabledTracks.append( _track );
	}
	void enableAutomation( Track * _track )
	{
		m_disabledTracks.removeAll( _track );
	}

protected:
	inline QString nodeName() const override
	{
		return "patterntrack";
	}


private:
	QList<Track *> m_disabledTracks;

	using infoMap = QMap<PatternTrack*, int>;
	static infoMap s_infoMap;

	friend class gui::PatternTrackView;
} ;



} // namespace lmms

#endif // LMMS_PATTERN_TRACK_H
