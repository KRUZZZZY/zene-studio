/*
 * TrackContainerView.cpp - view-component for TrackContainer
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

#include "TrackContainerView.h"
#include "TrackFolder.h"


#include <algorithm>

#include <QLayout>
#include <QPointer>
#include <QScrollBar>
#include <QSet>
#include <QWheelEvent>

#include "TrackContainer.h"
#include "AudioEngine.h"
#include "AutomationTrack.h"
#include "ControlTrackCreation.h"
#include "ControlTrackRouting.h"
#include "DataFile.h"
#include "DpiHelper.h"
#include "MainWindow.h"
#include "FileBrowser.h"
#include "ImportFilter.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "PatternTrack.h"
#include "Song.h"
#include "ArrangerFileDrop.h"
#include "DeprecationHelper.h"
#include "StringPairDrag.h"
#include "TrackPinStrip.h"
#include "TrackSpacers.h"
#include "TrackView.h"
#include "GuiApplication.h"
#include "PluginFactory.h"

namespace lmms
{

using namespace std;


InstrumentLoaderThread::InstrumentLoaderThread( QObject *parent, InstrumentTrack *it, QString name ) :
	QThread( parent ),
	m_it( it ),
	m_name( name )
{
	m_containerThread = thread();
}




void InstrumentLoaderThread::run()
{
	Instrument *i = m_it->loadInstrument(m_name, nullptr,
										 true /*always DnD*/);
	QObject *parent = i->parent();
	i->setParent( 0 );
	i->moveToThread( m_containerThread );
	i->setParent( parent );
}

namespace gui
{

TrackContainerView::TrackContainerView( TrackContainer * _tc ) :
	QWidget(),
	ModelView( nullptr, this ),
	JournallingObject(),
	SerializingObjectHook(),
	m_currentPosition( 0, 0 ),
	m_tc( _tc ),
	m_trackViews(),
	m_scrollArea( new scrollArea( this ) ),
	m_ppb( DEFAULT_PIXELS_PER_BAR ),
	m_rubberBand( new RubberBand( m_scrollArea ) ),
	m_pinStrip( new TrackPinStrip( this ) )
{
	m_tc->setHook( this );
	//keeps the direction of the widget, undepended on the locale
	setLayoutDirection( Qt::LeftToRight );

	// The main layout - by default it only contains the scroll area,
	// but SongEditor uses the layout to add a TimeLineWidget on top
	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing( 0 );
	layout->addWidget( m_pinStrip ); // 0.5.0 E21: pinned folders, above the rows that scroll
	layout->addWidget( m_scrollArea );

	// The widget that will contain all TrackViews
	auto scrollContent = new QWidget;
	m_scrollLayout = new QVBoxLayout( scrollContent );
	m_scrollLayout->setContentsMargins(0, 0, 0, 0);
	m_scrollLayout->setSpacing( 0 );
	m_scrollLayout->setSizeConstraint( QLayout::SetMinAndMaxSize );

	m_scrollArea->setWidget( scrollContent );
	m_scrollArea->setWidgetResizable(true);

	m_scrollArea->show();
	m_rubberBand->hide();
	m_rubberBand->setEnabled( false );

	setAcceptDrops( true );

	connect( Engine::getSong(), SIGNAL(timeSignatureChanged(int,int)),
						this, SLOT(realignTracks()));
	// The view is built on the next event-loop turn, as before. The track is held in a QPointer, and the view
	// is built only if the track is still in this container then: a track deleted in the meantime (an undo, a
	// removal in the same turn) is skipped, never dereferenced (m0 blocker, trackview-uaf). The signal itself is
	// caught directly, so the track is still alive when it is captured.
	connect( m_tc, &TrackContainer::trackAdded, this, [this]( Track * track )
	{
		QPointer<Track> added( track );
		QMetaObject::invokeMethod( this, [this, added]
		{
			const TrackContainer::TrackList & tracks = m_tc->tracks();
			if( added && std::find( tracks.begin(), tracks.end(), added.data() ) != tracks.end() )
			{
				createTrackView( added.data() );
			}
		}, Qt::QueuedConnection );
	}, Qt::DirectConnection );
	// A serialization restore deletes the container's tracks wholesale; the
	// views must be gone before that happens (see the slot and
	// docs/UNDO-RELEASE-CONFIG.md). Direct connection on purpose: the tracks
	// are deleted by the very next statement in TrackContainer::loadSettings.
	connect( m_tc, SIGNAL(aboutToClearTracks()),
			this, SLOT(removeAllTrackViews()) );
	// A visibility set applied (menu or socket) hides and shows rows.
	connect(m_tc, &TrackContainer::visibilityChanged, this, &TrackContainerView::realignTracks, Qt::QueuedConnection);
	// 0.5.0 F3 (WF-107): a spacer set, undone or loaded re-lays the rows out.
	connect(&TrackSpacers::instance(), &TrackSpacers::changed, this, &TrackContainerView::realignTracks, Qt::QueuedConnection);
}


void TrackContainerView::removeAllTrackViews()
{
	while( !m_trackViews.empty() )
	{
		delete m_trackViews.takeLast();
	}
	m_pinStrip->sync( m_trackViews, m_scrollLayout ); // drops the pinned rows' placeholders
}




TrackContainerView::~TrackContainerView()
{
	while( !m_trackViews.empty() )
	{
		delete m_trackViews.takeLast();
	}
}





void TrackContainerView::saveSettings( QDomDocument & _doc,
							QDomElement & _this )
{
	MainWindow::saveWidgetState( this, _this );
}




void TrackContainerView::loadSettings( const QDomElement & _this )
{
	MainWindow::restoreWidgetState( this, _this );
}




/*! The row a view for @a track takes among the rows @a views already holds: the place the track
 *  has in the model. A track this container does not hold goes at the end, the way every row used
 *  to. A restored track is NOT the last one - an undone removal puts it back at its saved index -
 *  and its view is built on the next event-loop turn, so appending the view drew the arrangement
 *  in a different order after the undo (gui-1202-session-c-automation-lanes-track-childre). */
static int rowForTrack( const TrackContainer* container, const QList<TrackView*>& views, const Track* track )
{
	const int modelIndex = container != nullptr && track != nullptr ? container->trackIndex( track ) : -1;
	if( modelIndex < 0 ) { return views.size(); }
	for( int row = 0; row < views.size(); ++row )
	{
		const Track* drawn = views.at( row )->getTrack();
		// The first row that belongs after the new one.
		if( drawn != nullptr && container->trackIndex( drawn ) > modelIndex ) { return row; }
	}
	return views.size();
}


TrackView * TrackContainerView::addTrackView( TrackView * _tv )
{
	// The row follows its track's place in the model, never the end of the list: the
	// track a queued trackAdded builds a view for is often not the last one.
	m_trackViews.insert( rowForTrack( m_tc, m_trackViews, _tv->getTrack() ), _tv );
	if (auto* folder = dynamic_cast<TrackFolder*>(_tv->getTrack()))
	{
		connect(folder, &TrackFolder::stateChanged, this, &TrackContainerView::realignTracks, Qt::QueuedConnection);
	}
	// 0.5.0 Q050-022: a track's automation-lane fold flag can change from the
	// agent surface (automation.lanes_set_collapsed) or from an undo/redo of that
	// command's Track checkpoint, not only from this view's own button. Listening
	// to the track's signal makes either path re-lay the rows, so no caller has to
	// call realignTracks() itself.
	connect(_tv->getTrack(), &Track::automationLanesCollapsedChanged,
		this, &TrackContainerView::realignTracks, Qt::QueuedConnection);
	m_scrollLayout->addWidget( _tv );
	connect(this, &TrackContainerView::positionChanged,
		_tv->getTrackContentWidget(), &TrackContentWidget::changePosition);
	realignTracks();
	return( _tv );
}




void TrackContainerView::removeTrackView( TrackView * _tv )
{
	int index = m_trackViews.indexOf( _tv );
	if( index != -1 )
	{
		m_trackViews.removeAt( index );

		disconnect(_tv->getTrackContentWidget());
		m_scrollLayout->removeWidget( _tv );

		realignTracks();
		if( Engine::getSong() )
		{
			Engine::getSong()->setModified();
		}
	}
}




void TrackContainerView::moveTrackView( TrackView * trackView, int indexTo )
{
	// Can't move out of bounds
	if ( indexTo >= m_trackViews.size() || indexTo < 0 ) { return; }

	// Does not need to move to itself
	int indexFrom = m_trackViews.indexOf( trackView );
	if ( indexFrom == indexTo ) { return; }

	PatternTrack::swapPatternTracks( trackView->getTrack(),
			m_trackViews[indexTo]->getTrack() );

	m_tc->moveTrack(trackView->getTrack(), indexTo);

	m_scrollLayout->removeWidget( trackView );
	m_scrollLayout->insertWidget( indexTo, trackView );

	m_trackViews.move( indexFrom, indexTo );

	realignTracks();
}




void TrackContainerView::moveTrackViewUp( TrackView * trackView )
{
	int index = m_trackViews.indexOf( trackView );

	moveTrackView( trackView, index - 1 );
}




void TrackContainerView::moveTrackViewDown( TrackView * trackView )
{
	int index = m_trackViews.indexOf( trackView );

	moveTrackView( trackView, index + 1 );
}

void TrackContainerView::scrollToTrackView( TrackView * _tv )
{
	if (!m_trackViews.contains(_tv))
	{
		qWarning("TrackContainerView::scrollToTrackView: TrackView is not owned by this");
	}
	else
	{
		int currentScrollTop = m_scrollArea->verticalScrollBar()->value();
		int scrollAreaHeight = m_scrollArea->size().height();
		int trackViewTop = _tv->pos().y();
		int trackViewBottom = trackViewTop + _tv->size().height();

		// displayed_location = widget_location - currentScrollTop
		// want to make sure that the widget top has displayed location > 0,
		// and widget bottom < scrollAreaHeight
		// trackViewTop - scrollY > 0 && trackViewBottom - scrollY < scrollAreaHeight
		// therefore scrollY < trackViewTop && scrollY > trackViewBottom - scrollAreaHeight
		int newScroll = std::max( trackViewBottom-scrollAreaHeight, std::min(currentScrollTop, trackViewTop) );
		m_scrollArea->verticalScrollBar()->setValue(newScroll);
	}
}




//! True when a folder above @a track, at any depth, is collapsed: its row is not shown.
static bool hiddenByFolder(const Track* track)
{
	for (const TrackFolder* folder = track->parentFolder(); folder != nullptr; folder = folder->parentFolder())
	{
		if (folder->isCollapsed()) { return true; }
	}
	return false;
}

/*! 0.5.0 Q050-022: true when @a track is an automation lane that follows an
 *  owner which is itself hidden or has its lanes folded away. The lane's own
 *  visibility flag is not consulted: folding the OWNER hides its children, the
 *  same way collapsing a folder hides its own - which is the whole promise of
 *  rendering lanes as the owner's children (research R-workflow-197). A lane
 *  whose owner is gone (an orphan) is NOT hidden here: there is no owner to
 *  fold, so the row stays reachable so a person or an agent can remove it. */
static bool hiddenUnderOwner(const Track* track)
{
	const auto* lane = dynamic_cast<const AutomationTrack*>(track);
	if (lane == nullptr || lane->followsTrack() < 0) { return false; }
	const TrackContainer* container = track->trackContainer();
	const Track* owner = container != nullptr ? container->findTrackById(lane->followsTrack()) : nullptr;
	if (owner == nullptr) { return false; }
	return !owner->isVisible() || owner->automationLanesCollapsed() || hiddenByFolder(owner);
}

/*! The rows reordered so every owning track is IMMEDIATELY followed by its child
 *  automation lanes - the arranger's "child" order - while every other row keeps
 *  its relative order. The relation is derived from followsTrack(), so a
 *  reordered owner's lanes come with it however the flat track list moved. */
static QList<TrackView*> groupedWithLaneChildren(const QList<TrackView*>& views)
{
	// Which owners THIS list holds: only a lane whose owner is still ahead in
	// the list may wait for it. A lane whose owner is not in the list at all (a
	// view of another container, or an orphan) is emitted where it stands below,
	// so its row stays reachable for a person or an agent to select and remove.
	QSet<int> ownersHere;
	for (TrackView* view : views)
	{
		const Track* track = view->getTrack();
		if (track != nullptr) { ownersHere.insert(track->id()); }
	}

	QList<TrackView*> ordered;
	QSet<TrackView*> placed;
	for (TrackView* view : views)
	{
		if (placed.contains(view)) { continue; }
		const auto* lane = dynamic_cast<const AutomationTrack*>(view->getTrack());
		// A lane met BEFORE its owner is DEFERRED, not placed: emit the owner
		// first and the lane follows right after it. Before the deferral a
		// downward move of the owner (which leaves the lane earlier in the flat
		// list) stranded the lane above it - moveTrackView() realigns and the
		// regrouping re-detaches the lane again (Q050-022 round-5 review).
		if (lane != nullptr && lane->followsTrack() >= 0 && ownersHere.contains(lane->followsTrack()))
		{
			continue;
		}
		ordered.append(view);
		placed.insert(view);
		// The owner's own walk, then every placed child too, so a lane that
		// follows a lane nests under its lane in the same sweep.
		QList<TrackView*> family{view};
		for (int parentRow = 0; parentRow < family.size(); ++parentRow)
		{
			const Track* owner = family.at(parentRow)->getTrack();
			if (owner == nullptr) { continue; }
			for (TrackView* candidate : views)
			{
				if (placed.contains(candidate)) { continue; }
				const auto* child = dynamic_cast<const AutomationTrack*>(candidate->getTrack());
				if (child != nullptr && child->followsTrack() >= 0 && child->followsTrack() == owner->id())
				{
					ordered.append(candidate);
					placed.insert(candidate);
					family.append(candidate);
				}
			}
		}
	}
	// Defensive tail: a deferred lane whose owner was never reached (a hand-made
	// follows cycle between lanes) keeps its row too, in its original order -
	// the regrouping must never delete views from the display list.
	for (TrackView* view : views)
	{
		if (!placed.contains(view))
		{
			ordered.append(view);
			placed.insert(view);
		}
	}
	return ordered;
}

void TrackContainerView::realignTracks()
{
	// Children first: a lane row sits directly under its owner anyway, but a
	// reorder (track.move, a drag) moves only the owner in the flat list, so the
	// display order is derived here rather than left wherever the reorder landed.
	m_trackViews = groupedWithLaneChildren(m_trackViews);
	for (const auto& trackView : m_trackViews)
	{
		// A collapsed folder's children leave the list (M3: the folder's collapse flag had no
		// affordance reading it); the folder's own row stays.
		// Hidden by a visibility set (the track's own view flag), by a collapsed folder, or by
		// an owner whose automation lanes are folded away (Q050-022).
		trackView->setVisible(trackView->getTrack()->isVisible() && !hiddenByFolder(trackView->getTrack())
			&& !hiddenUnderOwner(trackView->getTrack()));
		trackView->updateFolderIndent();
		trackView->applySpacer();
		trackView->update();
	}
	// 0.5.0 E21: a pinned folder's row to the strip above the scroll area, every other row back in order.
	m_pinStrip->sync( m_trackViews, m_scrollLayout );

	emit tracksRealigned();
}




TrackView * TrackContainerView::createTrackView( Track * _t )
{
	//m_tc->addJournalCheckPoint();

	// Avoid duplicating track views
	for (const auto& trackView : m_trackViews)
	{
		if (trackView->getTrack() == _t) { return trackView; }
	}

	return _t->createView( this );
}




void TrackContainerView::deleteTrackView( TrackView * _tv )
{
	//m_tc->addJournalCheckPoint();

	Track * t = _tv->getTrack();
	removeTrackView( _tv );
	delete _tv;

	Engine::audioEngine()->requestChangeInModel();
	delete t;
	Engine::audioEngine()->doneChangeInModel();
}




const TrackView * TrackContainerView::trackViewAt( const int _y ) const
{
	const int abs_y = _y + m_scrollArea->verticalScrollBar()->value();
	int y_cnt = 0;

//	debug code
//	qDebug( "abs_y %d", abs_y );

	for (const auto& trackView : m_trackViews)
	{
		if (trackView->parentWidget() != m_scrollArea->widget()) { continue; } // E21: a pinned row
		if (!trackView->isVisible()) { continue; }
		const int y_cnt1 = y_cnt;
		y_cnt += trackView->height();
		if (abs_y >= y_cnt1 && abs_y < y_cnt) { return trackView; }
	}
	return( nullptr );
}




bool TrackContainerView::allowRubberband() const
{
	return( false );
}




bool TrackContainerView::knifeMode() const
{
	return false;
}




void TrackContainerView::setPixelsPerBar( int ppb )
{
	m_ppb = ppb;

	// tell all TrackContentWidgets to update their background tile pixmap
	for (const auto& trackView : m_trackViews)
	{
		trackView->getTrackContentWidget()->updateBackground();
	}
}




void TrackContainerView::clearAllTracks()
{
	while( !m_trackViews.empty() )
	{
		TrackView * tv = m_trackViews.takeLast();
		Track * t = tv->getTrack();
		delete tv;
		delete t;
	}
	// Like removeAllTrackViews(): the deleted views may have left pinned rows in the
	// strip and zero-height placeholders in the scrolling list, keyed by the dead
	// view pointers. Syncing with the now-empty list drops those placeholders and
	// hides the empty strip, instead of leaving them for the next realignTracks().
	m_pinStrip->sync( m_trackViews, m_scrollLayout );
}




void TrackContainerView::dragEnterEvent( QDragEnterEvent * _dee )
{
	// A file from a plug-in editor or the desktop: taken by the song only (0.5.0 L04, Q050-031).
	if (arrangerdrop::carriesFile(_dee->mimeData()))
	{
		if (m_tc == Engine::getSong()) { _dee->acceptProposedAction(); }
		return;
	}
	StringPairDrag::processDragEnterEvent( _dee,
		QString( "presetfile,pluginpresetfile,samplefile,instrument,"
				"importedproject,soundfontfile,patchfile,vstpluginfile,projectfile,"
				"track_%1,track_%2" ).
						arg( static_cast<int>(Track::Type::Instrument) ).
						arg( static_cast<int>(Track::Type::Sample) ) );
}




void TrackContainerView::stopRubberBand()
{
	m_rubberBand->hide();
	m_rubberBand->setEnabled( false );
}




void TrackContainerView::dropEvent( QDropEvent * _de )
{
	if (arrangerdrop::carriesFile(_de->mimeData()))
	{
		// The empty space below the tracks: the file gets a new track of its kind at the drop's time.
		const bool made = m_tc == Engine::getSong()
			&& arrangerdrop::dropFileAndReport(_de->mimeData(), nullptr, arrangerdrop::tickAtContainerX(this, position(_de).x()),
				arrangerdrop::dropModifiers(_de));
		if (made) { _de->acceptProposedAction(); }
		else { _de->ignore(); }
		return;
	}
	QString type = StringPairDrag::decodeKey( _de );
	QString value = StringPairDrag::decodeValue( _de );
	if( type == "instrument" )
	{
		auto it = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, m_tc));
		control::assignNewTrackChannel(it);
		auto ilt = new InstrumentLoaderThread(this, it, value);
		ilt->start();
		//it->toggledInstrumentTrackButton( true );
		_de->accept();
	}
	else if( type == "samplefile" || type == "pluginpresetfile"
		|| type == "soundfontfile" || type == "vstpluginfile"
		|| type == "patchfile" )
	{
		auto it = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, m_tc));
		PluginFactory::PluginInfoAndKey piakn =
			getPluginFactory()->pluginSupportingExtension(FileItem::extension(value));
		bool refused = false;
		Instrument * i = it->loadInstrument(piakn.info.name(), &piakn.key, false, &refused);
		if (!refused) { i->loadFile( value ); }  // Q050-359: a refused load answers a placeholder that opens nothing
		control::assignNewTrackChannel(it);  // after the load: the channel takes the name the file gave the track
		//it->toggledInstrumentTrackButton( true );
		_de->accept();
	}
	else if( type == "presetfile" )
	{
		DataFile dataFile( value );
		auto it = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, m_tc));
		it->loadPreset(dataFile.content().toElement());
		control::assignNewTrackChannel(it);  // after the load: a preset resets the route and names the track

		//it->toggledInstrumentTrackButton( true );
		_de->accept();
	}
	else if( type == "importedproject" )
	{
		ImportFilter::import( value, m_tc );
		_de->accept();
	}

	else if( type == "projectfile")
	{
		if( getGUI()->mainWindow()->mayChangeProject(true) )
		{
			getGUI()->mainWindow()->openProjectFile( value );
		}
		_de->accept();
	}

	else if( type.left( 6 ) == "track_" )
	{
		DataFile dataFile( value.toUtf8() );
		Track* copy = Track::create( dataFile.content().firstChild().toElement(), m_tc );
		// The copy is one undo step, as every track a command creates is (control::recordCreatedTrack). Only the
		// song's own container is journalled: that step removes the track from the song, and a pattern's
		// container is not the song.
		if( copy != nullptr && m_tc == Engine::getSong() ) { control::recordCreatedTrack( copy ); }
		_de->accept();
	}
}




RubberBand *TrackContainerView::rubberBand() const
{
	return m_rubberBand;
}




TrackContainerView::scrollArea::scrollArea( TrackContainerView * _parent ) :
	QScrollArea( _parent ),
	m_trackContainerView( _parent )
{
	setFrameStyle( QFrame::NoFrame );
	setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	setAccessibleName(tr("Tracks")); // R8.5
}




void TrackContainerView::scrollArea::wheelEvent( QWheelEvent * _we )
{
	// always pass wheel-event to parent-widget (song-editor
	// pattern-editor etc.) because they might want to use it for zooming
	// or scrolling left/right if a modifier-key is pressed, otherwise
	// they do not accept it and we pass it up to QScrollArea
	m_trackContainerView->wheelEvent( _we );
	if( !_we->isAccepted() )
	{
		QScrollArea::wheelEvent( _we );
	}
}




unsigned int TrackContainerView::totalHeightOfTracks() const
{
	unsigned int heightSum = 0;
	for (auto & trackView : m_trackViews)
	{
		heightSum += scaledPixels(trackView->getTrack()->getHeight()) + trackView->spacerPixels();
	}
	return heightSum;
}

} // namespace gui


} // namespace lmms
