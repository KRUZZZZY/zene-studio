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
}




namespace
{

// The pattern this view strips on teardown, or -1 to strip nothing. Only a
// LIVE track resolves: while it lives the registry lookup follows swaps and
// earlier deletions. Once the track is destroyed its clips are deleted by
// ~PatternTrack (PatternStore::removePattern), each ClipView closes itself
// from destroyedClip, and survivors shift down --- any by-number strip then
// would hit a survivor that moved into the deleted bar. A dead track must
// strip nothing. findPatternTrack compares pointers only, so it never
// dereferences the (possibly freed) track object.
int patternForTeardown(PatternTrack* track)
{
	if (track == nullptr)
	{
		return -1;
	}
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
	return -1;
}

} // namespace

PatternTrackView::~PatternTrackView()
{
	// cluster 5210: strip only while the track still lives. A destroyed
	// track's clips already closed their own views during removePattern, and
	// survivors shifted into its bar --- stripping by number here would remove
	// a survivor (the pre-fix code read 0 from the erased entry and stripped
	// pattern 0 in all cases).
	const int pattern = patternForTeardown(m_patternTrack);
	if (pattern >= 0 && getGUI() != nullptr && getGUI()->patternEditor() != nullptr)
	{
		getGUI()->patternEditor()->m_editor->removeViewsForPattern(pattern);
	}
}




bool PatternTrackView::close()
{
	const int pattern = patternForTeardown(m_patternTrack);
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
