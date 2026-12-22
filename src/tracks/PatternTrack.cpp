/*
 * PatternTrack.cpp - a track representing a pattern in the PatternStore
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
#include "PatternTrack.h"

#include <QDomElement>

#include "AudioEngine.h"
#include "Engine.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "PatternTrackView.h"
#include "PlayHandle.h"
#include "SessionModel.h"
#include "SessionPlayback.h"
#include "SessionScheduler.h"
#include "Song.h"


namespace lmms
{


PatternTrack::infoMap PatternTrack::s_infoMap;


namespace
{

//! Q050-489: applies @a remap to the song's session grid and tells the launcher what moved (SessionPlayback.h).
//! A project being cleared has already emptied its grid (Song::clearProject), so this is a no-op there.
template<typename Remap>
void followPatternNumbers( Remap remap )
{
	Song* song = Engine::getSong();
	if( song == nullptr ) { return; }
	const SessionModel before = song->sessionModel();
	if( remap( song->sessionModel() ) > 0 )
	{
		syncSessionLauncher( song->sessionScheduler(), before, song->sessionModel() );
		song->setModified();
	}
}

} // namespace


PatternTrack::PatternTrack(TrackContainer* tc) :
	Track(Track::Type::Pattern, tc)
{
	int patternNum = s_infoMap.size();
	s_infoMap[this] = patternNum;

	setName(tr("Pattern %1").arg(patternNum));
	Engine::patternStore()->createClipsForPattern(patternNum);
	Engine::patternStore()->setCurrentPattern(patternNum);
	Engine::patternStore()->updateComboBox();

	connect( this, SIGNAL(nameChanged()),
		Engine::patternStore(), SLOT(updateComboBox()));
}




PatternTrack::~PatternTrack()
{
	Engine::audioEngine()->removePlayHandlesOfTypes( this,
					PlayHandle::Type::NotePlayHandle
					| PlayHandle::Type::InstrumentPlayHandle
					| PlayHandle::Type::SamplePlayHandle );

	// A track whose registry entry is gone has no pattern number, and 0 is pattern
	// zero: nothing is removed or renumbered in its name (cluster 5212).
	const auto pattern = patternNumber();
	if (pattern) { Engine::patternStore()->removePattern(*pattern); }
	for( infoMap::iterator it = s_infoMap.begin(); it != s_infoMap.end();
									++it )
	{
		if (pattern && it.value() > *pattern)
		{
			--it.value();
		}
	}
	s_infoMap.remove( this );
	if (pattern)
	{
		// Q050-489: session cells name a pattern by this number, so they follow the renumbering (SessionModel.h).
		const int removed = *pattern;
		followPatternNumbers( [removed]( SessionModel& model ) { return model.patternRemoved( removed ); } );
	}

	// remove us from the Song and update the pattern selection combobox to reflect the change
	trackContainer()->removeTrack( this );
	Engine::patternStore()->updateComboBox();
}




// play _frames frames of given Clip within starting with _start
bool PatternTrack::play( const TimePos & _start, const f_cnt_t _frames,
					const f_cnt_t _offset, int _clip_num )
{
	if( isMuted() )
	{
		return false;
	}

	// No registry entry means no pattern to play: 0 would play pattern zero (cluster 5212).
	const auto pattern = patternNumber();
	if( !pattern )
	{
		return false;
	}

	if( _clip_num >= 0 )
	{
		return Engine::patternStore()->play(_start, _frames, _offset, *pattern);
	}

	clipVector clips;
	getClipsInRange( clips, _start, _start + static_cast<int>( _frames / Engine::framesPerTick() ) );

	if( clips.size() == 0 )
	{
		return false;
	}

	TimePos lastPosition;
	TimePos lastLength;
	tick_t lastOffset = 0;
	for (const auto& clip : clips)
	{
		if (!clip->isMuted() && clip->startPosition() >= lastPosition)
		{
			lastPosition = clip->startPosition();
			lastLength = clip->length();
			tick_t patternLength = Engine::patternStore()->lengthOfPattern(static_cast<PatternClip*>(clip)->patternIndex())
					* TimePos::ticksPerBar();
			lastOffset = patternLength - (clip->startTimeOffset() % patternLength);
			if (lastOffset == patternLength)
			{
				lastOffset = 0;
			}
		}
	}

	if( _start - lastPosition < lastLength )
	{
		return Engine::patternStore()->play(_start - lastPosition + lastOffset, _frames, _offset, *pattern);
	}
	return false;
}




gui::TrackView* PatternTrack::createView(gui::TrackContainerView* tcv)
{
	return new gui::PatternTrackView(this, tcv);
}




Clip* PatternTrack::createClip(const TimePos & pos)
{
	auto pc = new PatternClip(this);
	pc->movePosition(pos);
	return pc;
}




void PatternTrack::saveTrackSpecificSettings(QDomDocument& doc, QDomElement& _this, bool presetMode)
{
//	_this.setAttribute( "icon", m_trackLabel->pixmapFile() );
/*	_this.setAttribute( "current", s_infoMap[this] ==
					engine::getPatternEditor()->currentPattern() );*/
	// Only pattern zero carries the pattern store; a track with no registry entry is
	// not pattern zero (cluster 5212).
	const auto pattern = patternNumber();
	if( pattern && *pattern == 0 &&
			_this.parentNode().parentNode().nodeName() != "clonedtrack" &&
			_this.parentNode().parentNode().nodeName() != "journaldata" )
	{
		Engine::patternStore()->saveState(doc, _this);
	}
	// If we are creating drag-n-drop data for Track::clone() only save pattern ID, not pattern content
	if (_this.parentNode().parentNode().nodeName() == "clonedtrack" && pattern)
	{
		_this.setAttribute("sourcepattern", *pattern);
	}
}




void PatternTrack::loadTrackSpecificSettings(const QDomElement& _this)
{
/*	if( _this.attribute( "icon" ) != "" )
	{
		m_trackLabel->setPixmapFile( _this.attribute( "icon" ) );
	}*/

	// If data was created by Track::clone(), do not add any tracks to the pattern(-editor)
	// instead create a new copy of the clip on each track
	if (_this.hasAttribute("sourcepattern"))
	{
		const int src = _this.attribute("sourcepattern").toInt();
		// A track with no registry entry has no pattern to receive the clone (cluster 5212).
		const auto dst = patternNumber();
		// copy clips of all tracks from source pattern (at bar "src") to destination
		// clips (which are created if they do not exist yet)
		if (dst)
		{
			for (const auto& track : Engine::patternStore()->tracks())
			{
				Clip::copyStateTo(track->getClip(src), track->getClip(*dst));
			}
		}
		setName( tr( "Clone of %1" ).arg(
					_this.parentNode().toElement().attribute( "name" ) ) );
	}
	else
	{
		QDomNode node = _this.namedItem(
					TrackContainer::classNodeName() );
		if( node.isElement() )
		{
			Engine::patternStore()->restoreState(node.toElement());
		}
	}
/*	doesn't work yet because PatternTrack-ctor also sets current pattern so if
	pattern tracks are created after this function is called, this doesn't
	help at all....
	if( _this.attribute( "current" ).toInt() )
	{
		engine::getPatternEditor()->setCurrentPattern( s_infoMap[this] );
	}*/
}




// return pointer to PatternTrack specified by pattern_num
PatternTrack* PatternTrack::findPatternTrack(int pattern_num)
{
	for( infoMap::iterator it = s_infoMap.begin(); it != s_infoMap.end();
									++it )
	{
		if (it.value() == pattern_num)
		{
			return it.key();
		}
	}
	return nullptr;
}




void PatternTrack::swapPatternTracks(Track* track1, Track* track2)
{
	auto t1 = dynamic_cast<PatternTrack*>(track1);
	auto t2 = dynamic_cast<PatternTrack*>(track2);
	if( t1 != nullptr && t2 != nullptr )
	{
		// operator[] would fabricate a 0 - pattern zero - for a track with no entry
		// (cluster 5212): a swap of a track that has no pattern number does nothing.
		auto first1 = s_infoMap.find( t1 );
		auto second1 = s_infoMap.find( t2 );
		if( first1 != s_infoMap.end() && second1 != s_infoMap.end() )
		{
			qSwap( *first1, *second1 );
			Engine::patternStore()->swapPattern(*first1, *second1);
			Engine::patternStore()->setCurrentPattern(*first1);
			const int first = *first1;
			const int second = *second1;
			followPatternNumbers( [first, second]( SessionModel& model ) { return model.patternsSwapped( first, second ); } );
		}
	}
}


} // namespace lmms
