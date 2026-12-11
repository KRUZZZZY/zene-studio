/*
 * PatternTrackView.cpp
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
 
#include "PatternTrackView.h"

#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "TrackLabelButton.h"

namespace lmms::gui
{

PatternTrackView::PatternTrackView(PatternTrack* pt, TrackContainerView* tcv) :
	TrackView(pt, tcv),
	m_patternTrack(pt)
{
	setFixedHeight(trackLaneHeight());
	// drag'n'drop with pattern tracks only causes troubles (and makes no sense too), so disable it
	setAcceptDrops( false );

	m_trackLabel = new TrackLabelButton( this, getTrackSettingsWidget() );
	m_trackLabel->setIcon( embed::getIconPixmap("pattern_track"));
	m_trackLabel->move( 3, 1 );
	m_trackLabel->show();
	connect( m_trackLabel, SIGNAL(clicked(bool)),
			this, SLOT(clickedTrackLabel()));
	setModel(pt);
	// Capture AFTER TrackView's constructor, whose modelChanged() connection can
	// already have closed this view (destroyedTrack during a wholesale restore):
	// the number must be ours before any teardown reads it.
	m_patternIndex = pt->patternIndex();
}




namespace
{

// The pattern this view strips on teardown. The cached number covers the track
// dying first (its destructor erased the registry entry, so a lookup now reads
// 0 -- a real index); a live lookup covers a swap, which renumbers the track
// while its view lives. -1 (never captured) strips nothing rather than slot 0.
int patternForTeardown(PatternTrack* track, int cached)
{
	if (cached < 0 || track == nullptr)
	{
		return cached;
	}
	// The live registration is the source of truth while the track lives: a swap
	// renumbers it, and findPatternTrack compares pointers only. When the track
	// is already destroyed its entry is erased, no live number matches the
	// pointer, and the cached number -- captured at construction -- is this
	// view's own. A recycled address is only a risk if a new track reuses it
	// before this view dies; the loop then finds the LIVE track at its number,
	// which is also the number teardown must strip for that address.
	for (int n = 0; ; ++n)
	{
		PatternTrack* found = PatternTrack::findPatternTrack(n);
		if (found == nullptr)
		{
			break;
		}
		if (found == track)
		{
			return n;
		}
	}
	return cached;
}

} // namespace

PatternTrackView::~PatternTrackView()
{
	// cluster 5210: the track's own destructor erases its registry entry BEFORE
	// this runs (the view is closed from destroyedTrack(), or deleted by
	// deleteTrackView()/removeAllTrackViews() after the track is gone), so
	// s_infoMap.value(m_patternTrack) would read 0 -- a real pattern index --
	// and strip pattern 0's views instead of this track's. The cached number
	// is this view's own, refreshed from the live track while it still lives.
	const int pattern = patternForTeardown(m_patternTrack, m_patternIndex);
	if (pattern >= 0 && getGUI() != nullptr && getGUI()->patternEditor() != nullptr)
	{
		getGUI()->patternEditor()->m_editor->removeViewsForPattern(pattern);
	}
}




bool PatternTrackView::close()
{
	const int pattern = patternForTeardown(m_patternTrack, m_patternIndex);
	if (pattern >= 0 && getGUI() != nullptr && getGUI()->patternEditor() != nullptr)
	{
		getGUI()->patternEditor()->m_editor->removeViewsForPattern(pattern);
	}
	return TrackView::close();
}




void PatternTrackView::clickedTrackLabel()
{
	Engine::patternStore()->setCurrentPattern(m_patternTrack->patternIndex());
	getGUI()->mainWindow()->togglePatternEditorWin(true);
}


} // namespace lmms::gui
