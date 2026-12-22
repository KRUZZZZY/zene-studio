/*
 * TrackView.cpp - implementation of TrackView class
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


#include "TrackView.h"

#include "TrackFolder.h"

#include <algorithm>

#include <QApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QStyleOption>
#include <QTimer>


#include "ArrangerFileDrop.h"
#include "AudioEngine.h"
#include "AutomatableButton.h"
#include "AutomationTrack.h"
#include "ConfigManager.h"
#include "ControlReversibility.h"
#include "ControlStructuralSupport.h"
#include "ControlTrackCreation.h"
#include "DesignTokens.h"
#include "DataFile.h"
#include "DeprecationHelper.h"
#include "DpiHelper.h"
#include "Engine.h"
#include "FadeButton.h"
#include "GuiApplication.h"
#include "Song.h"
#include "SongEditor.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "TrackGrip.h"
#include "TrackContainer.h"
#include "TrackContainerView.h"
#include "TrackSpacers.h"
#include "TakeLaneRows.h"
#include "ClipView.h"


namespace lmms::gui
{

int trackLaneHeight()
{
	// The clip is the 44 px target and the rest of the lane is the touch gap to the next track's
	// clip. Standard mode keeps its 32 px lane.
	return tokens::accessibleMode()
		? std::max(DEFAULT_TRACK_HEIGHT, tokens::targetSize() + tokens::targetSpacing(0))
		: DEFAULT_TRACK_HEIGHT;
}

int trackOperationsWidth(bool compact)
{
	const int standard = compact ? TRACK_OP_WIDTH_COMPACT : TRACK_OP_WIDTH;
	if (!tokens::accessibleMode()) { return standard; }
	// The grip, then the Actions/Mute/Solo/Arm and automation-lane buttons - the most any track shows - a touch gap apart.
	const int grip = tokens::targetSize();
	const int buttons = 5 * tokens::targetSize() + 4 * tokens::targetSpacing(2);
	// QToolButton styles can render a 50 px square after control cues; leave a final 8 px touch
	// inset so the last control stays within this column on every platform style.
	return std::max(standard, grip + buttons + 2 * tokens::space::xs + tokens::targetSpacing(2));
}

int trackSettingsWidth(bool compact)
{
	const int standard = compact ? DEFAULT_SETTINGS_WIDGET_WIDTH_COMPACT : DEFAULT_SETTINGS_WIDGET_WIDTH;
	if (!tokens::accessibleMode()) { return standard; }
	// Wide enough for the name, channel, monitor and the two knobs at target size with touch gaps.
	return std::max(standard, 520);
}

namespace
{

//! WF-107: a spacer's band - darker than a row, a divider line at its middle, its label at the left.
void paintSpacer(QPainter& p, const QRect& band, const QString& label)
{
	p.fillRect(band, QColor(20, 22, 25));
	p.setPen(QColor(70, 76, 84));
	const int middle = band.center().y();
	if (label.isEmpty())
	{
		p.drawLine(band.left() + 8, middle, band.right() - 8, middle);
		return;
	}
	const QRect text = p.fontMetrics().boundingRect(label);
	p.drawText(band.left() + 10, middle + text.height() / 2 - p.fontMetrics().descent(), label);
	p.drawLine(band.left() + 18 + text.width(), middle, band.right() - 8, middle);
}

} // namespace

/*! \brief Create a new track View.
 *
 *  The track View is handles the actual display of the track, including
 *  displaying its various widgets and the track segments.
 *
 *  \param track The track to display.
 *  \param tcv The track Container View for us to be displayed in.
 *  \todo Is my description of these properties correct?
 */
TrackView::TrackView( Track * track, TrackContainerView * tcv ) :
	QWidget( tcv->contentWidget() ),   /*!< The Track Container View's content widget. */
	ModelView( nullptr, this ),            /*!< The model view of this track */
	m_track( track ),                  /*!< The track we're displaying */
	m_trackContainerView( tcv ),       /*!< The track Container View we're displayed in */
	m_trackOperationsWidget( this ),    /*!< Our trackOperationsWidget */
	m_trackSettingsWidget( this ),      /*!< Our trackSettingsWidget */
	m_trackContentWidget( this ),       /*!< Our trackContentWidget */
	m_action( Action::None )                /*!< The action we're currently performing */
{
	setAutoFillBackground( true );
	QPalette pal;
	pal.setColor( backgroundRole(), QColor( 32, 36, 40 ) );
	setPalette( pal );

	m_trackSettingsWidget.setAutoFillBackground( true );

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing( 0 );
	layout->addWidget( &m_trackOperationsWidget );
	layout->addWidget( &m_trackSettingsWidget );
	layout->addWidget( &m_trackContentWidget, 1 );
	setFixedHeight(std::max(scaledPixels(m_track->getHeight()), trackLaneHeight()));

	resizeEvent( nullptr );

	setAcceptDrops( true );
	setAttribute( Qt::WA_DeleteOnClose, true );


	connect( m_track, SIGNAL(destroyedTrack()), this, SLOT(close()));
	// The clip's view is built on the next event-loop turn, as before. The clip is held in a QPointer, and the
	// view is built only if the clip is still on this track then: a clip deleted in the meantime (an undo, a
	// removal in the same turn) is skipped, never dereferenced (m0 blocker, trackview-uaf).
	connect( m_track, &Track::clipAdded, this, [this]( Clip * clip )
	{
		QPointer<Clip> added( clip );
		QMetaObject::invokeMethod( this, [this, added]
		{
			Track * const track = added ? added->getTrack() : nullptr;
			if( track == nullptr || track != getTrack() ) { return; }
			const Track::clipVector & clips = track->getClips();
			if( std::find( clips.begin(), clips.end(), added.data() ) != clips.end() )
			{
				createClipView( added.data() );
			}
		}, Qt::QueuedConnection );
	}, Qt::DirectConnection );

	connect( &m_track->m_mutedModel, SIGNAL(dataChanged()),
			&m_trackContentWidget, SLOT(update()));

	connect(&m_track->m_mutedModel, SIGNAL(dataChanged()),
			this, SLOT(muteChanged()));

	connect( &m_track->m_soloModel, SIGNAL(dataChanged()),
			m_track, SLOT(toggleSolo()), Qt::DirectConnection );
	
	auto trackGrip = m_trackOperationsWidget.getTrackGrip();
	connect(trackGrip, &TrackGrip::grabbed, this, &TrackView::onTrackGripGrabbed);
	connect(trackGrip, &TrackGrip::released, this, &TrackView::onTrackGripReleased);

	// create views for already existing clips
	for (const auto& clip : m_track->m_clips)
	{
		createClipView(clip);
	}

	// 0.5.0 L03 (Q050-123): a sample track's take lanes get rows of their own over the content
	// area. The rows are hidden while the track has no lanes and take no mouse input, so an
	// ordinary track's arrangement is untouched. Later lanes, clip edits and undos are read
	// back by the rows' own watch.
	if (m_track->type() == Track::Type::Sample)
	{
		new TakeLaneRows{m_track, this};
	}

	m_trackContainerView->addTrackView( this );
	// WF-107: the subclasses set their own height after this constructor; the spacer goes on after them.
	// Q050-317.1: the runner is bound to this view, but the TRACK it reads is not owned by the view. A
	// document replacement (project.new / project.new_document, an opened project) deletes the track while
	// this zero-delay callback is still queued, and updateFolderIndent()/applySpacer() then dereference a
	// freed Track - measured as a SIGSEGV in updateFolderIndent right after project.new_document answered.
	// So the callback asks the view whether it still owns a live track before reading it: the view is
	// destroyed with its Qt parent, which cancels the callback, and a view whose track went early is silent.
	QTimer::singleShot(0, this, [this]
	{
		// The POINTER is compared, never dereferenced: by now it may name a freed Track, and only
		// the container's live list can say whether the model this view was built for is still there.
		const auto& live = m_trackContainerView->model()->tracks();
		if (m_track == nullptr || std::find(live.begin(), live.end(), m_track) == live.end()) { return; }
		updateFolderIndent();
		applySpacer();
	});
}








void TrackView::updateFolderIndent()
{
	constexpr int IndentPerLevel = 10;
	int depth = 0;
	QString path;
	// 0.5.0 Q050-022: an automation lane is drawn one step in from its OWNER, the
	// same way a folder's child is drawn one step in from the folder. The owner's
	// own folder depth is inherited, so a lane under a track inside a folder keeps
	// both indents.
	const Track* indentFrom = getTrack();
	QString laneOwnerName;
	if (const auto* lane = dynamic_cast<const AutomationTrack*>(getTrack()))
	{
		if (lane->followsTrack() >= 0)
		{
			const TrackContainer* container = getTrack()->trackContainer();
			const Track* owner = container != nullptr ? container->findTrackById(lane->followsTrack()) : nullptr;
			if (owner != nullptr)
			{
				indentFrom = owner;
				++depth;
				laneOwnerName = owner->name();
			}
		}
	}
	for (const TrackFolder* folder = indentFrom->parentFolder(); folder != nullptr; folder = folder->parentFolder())
	{
		++depth;
		path = path.isEmpty() ? folder->name() : folder->name() + QStringLiteral(" / ") + path;
	}
	const int indent = depth * IndentPerLevel;
	m_trackSettingsWidget.setContentsMargins(indent, 0, 0, 0);
	if (m_trackSettingsWidget.layout() == nullptr)
	{
		constexpr auto BaseXProperty = "_zeneFolderIndentBaseX";
		for (QWidget* child : m_trackSettingsWidget.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
		{
			QVariant baseX = child->property(BaseXProperty);
			if (!baseX.isValid())
			{
				baseX = child->x();
				child->setProperty(BaseXProperty, baseX);
			}
			child->move(baseX.toInt() + indent, child->y());
		}
	}
	if (!laneOwnerName.isEmpty())
	{
		path = path.isEmpty() ? laneOwnerName : laneOwnerName + QStringLiteral(" / ") + path;
		m_trackSettingsWidget.setAccessibleDescription(tr("Automation lane under %1").arg(path));
	}
	else
	{
		m_trackSettingsWidget.setAccessibleDescription(depth == 0 ? QString() : tr("In folder %1").arg(path));
	}
}


/*! \brief Resize this track View.
 *
 *  \param re the Resize Event to handle.
 */
void TrackView::resizeEvent( QResizeEvent * re )
{
	if( ConfigManager::inst()->value( "ui",
					  "compacttrackbuttons" ).toInt() )
	{
		m_trackOperationsWidget.setFixedSize(trackOperationsWidth(true), laneHeight() - 1);
		m_trackSettingsWidget.setFixedSize(trackSettingsWidth(true), laneHeight() - 1);
	}
	else
	{
		m_trackOperationsWidget.setFixedSize(trackOperationsWidth(false), laneHeight() - 1);
		m_trackSettingsWidget.setFixedSize(trackSettingsWidth(false), laneHeight() - 1);
	}

	m_trackContentWidget.setFixedHeight( laneHeight() );
}




int TrackView::spacerPixels() const
{
	return scaledPixels(TrackSpacers::instance().spacer(m_track->id()).height);
}




void TrackView::applySpacer()
{
	const int spacer = spacerPixels();
	// No spacer now and none before: the row is left exactly as it always was.
	if (layout() == nullptr || (spacer == 0 && layout()->contentsMargins().bottom() == 0)) { return; }
	layout()->setContentsMargins(0, 0, 0, spacer);
	setFixedHeight(std::max(scaledPixels(m_track->getHeight()), trackLaneHeight()) + spacer);
}




/*! \brief Update this track View and all its content objects.
 *
 */
void TrackView::update()
{
	m_trackContentWidget.update();
	if( !m_trackContainerView->fixedClips() )
	{
		m_trackContentWidget.changePosition();
	}
	QWidget::update();
}




/*! \brief Create a menu for assigning/creating channels for this track.
 *
 */
QMenu * TrackView::createMixerMenu(QString title, QString newMixerLabel)
{
	Q_UNUSED(title)
	Q_UNUSED(newMixerLabel)
	return nullptr;
}




/*! \brief Close this track View.
 *
 */
bool TrackView::close()
{
	m_trackContainerView->removeTrackView( this );
	return QWidget::close();
}




/*! \brief Register that the model of this track View has changed.
 *
 */
void TrackView::modelChanged()
{
	m_track = castModel<Track>();
	Q_ASSERT( m_track != nullptr );
	connect( m_track, SIGNAL(destroyedTrack()), this, SLOT(close()));
	m_trackOperationsWidget.m_muteBtn->setModel( &m_track->m_mutedModel );
	m_trackOperationsWidget.m_soloBtn->setModel( &m_track->m_soloModel );
	ModelView::modelChanged();
	setFixedHeight(std::max(scaledPixels(m_track->getHeight()), trackLaneHeight()));
	applySpacer();  // WF-107: a no-op for a row without a spacer
}




/*! \brief Start a drag event on this track View.
 *
 *  \param dee the DragEnterEvent to start.
 */
void TrackView::dragEnterEvent( QDragEnterEvent * dee )
{
	// A file from a plug-in editor or the desktop (0.5.0 L04, Q050-031).
	if (arrangerdrop::carriesFile(dee->mimeData()))
	{
		dee->acceptProposedAction();
		return;
	}
	StringPairDrag::processDragEnterEvent( dee, "track_" +
					QString::number( static_cast<int>(m_track->type()) ) );
}




/*! \brief Accept a drop event on this track View.
 *
 *  We only accept drop events that are of the same type as this track.
 *  If so, we decode the data from the drop event by just feeding it
 *  back into the engine as a state.
 *
 *  \param de the DropEvent to handle.
 */
void TrackView::dropEvent( QDropEvent * de )
{
	if (arrangerdrop::carriesFile(de->mimeData()))
	{
		const TimePos tick = arrangerdrop::tickAtContainerX(trackContainerView(), position(de).x());
		if (arrangerdrop::dropFileAndReport(de->mimeData(), m_track, tick, arrangerdrop::dropModifiers(de))) { de->acceptProposedAction(); }
		else { de->ignore(); }
		return;
	}
	QString type = StringPairDrag::decodeKey( de );
	QString value = StringPairDrag::decodeValue( de );
	if( type == ( "track_" + QString::number( static_cast<int>(m_track->type()) ) ) )
	{
		// value contains our XML-data so simply create a
		// DataFile which does the rest for us...
		DataFile dataFile( value.toUtf8() );
		Engine::audioEngine()->requestChangeInModel();
		m_track->restoreState( dataFile.content().firstChild().toElement() );
		Engine::audioEngine()->doneChangeInModel();
		de->accept();
	}
}




/*! \brief Handle a mouse press event on this track View.
 *
 *  If this track container supports rubber band selection, let the
 *  widget handle that and don't bother with any other handling.
 *
 *  If the left mouse button is pressed, we handle two things.  If
 *  SHIFT is pressed, then we resize vertically.  Otherwise we start
 *  the process of moving this track to a new position.
 *
 *  Otherwise we let the widget handle the mouse event as normal.
 *
 *  \param me the MouseEvent to handle.
 */
void TrackView::mousePressEvent( QMouseEvent * me )
{
	const auto pos = position(me);

	// If previously dragged too small, restore on shift-leftclick
	if( laneHeight() < scaledPixels(DEFAULT_TRACK_HEIGHT) &&
		me->modifiers() & Qt::ShiftModifier &&
		me->button() == Qt::LeftButton )
	{
		setFixedHeight(scaledPixels(DEFAULT_TRACK_HEIGHT) + spacerPixels());
		m_track->setHeight( DEFAULT_TRACK_HEIGHT );
	}


	const bool compactTrackButtons = ConfigManager::inst()->value("ui", "compacttrackbuttons").toInt() == 1;
	const int widgetTotal = trackSettingsWidth(compactTrackButtons) + trackOperationsWidth(compactTrackButtons);
	if (m_trackContainerView->allowRubberband() == true  && pos.x() > widgetTotal)
	{
		QWidget::mousePressEvent( me );
	}
	else if( me->button() == Qt::LeftButton )
	{
		if( me->modifiers() & Qt::ShiftModifier )
		{
			m_action = Action::Resize;
			QCursor::setPos(mapToGlobal(QPoint(pos.x(), height())));
			QApplication::setOverrideCursor(Qt::SizeVerCursor);
		}

		me->accept();
	}
	else
	{
		QWidget::mousePressEvent( me );
	}
}




/*! \brief Handle a mouse move event on this track View.
 *
 *  If this track container supports rubber band selection, let the
 *  widget handle that and don't bother with any other handling.
 *
 *  Otherwise if we've started the move process (from mousePressEvent())
 *  then move ourselves into that position, reordering the track list
 *  with moveTrackViewUp() and moveTrackViewDown() to suit.  We make a
 *  note of this in the undo journal in case the user wants to undo this
 *  move.
 *
 *  Likewise if we've started a resize process, handle this too, making
 *  sure that we never go below the minimum track height.
 *
 *  \param me the MouseEvent to handle.
 */
void TrackView::mouseMoveEvent( QMouseEvent * me )
{
	const auto pos = position(me);

	const bool compactTrackButtons = ConfigManager::inst()->value("ui", "compacttrackbuttons").toInt() == 1;
	const int widgetTotal = trackSettingsWidth(compactTrackButtons) + trackOperationsWidth(compactTrackButtons);
	if (m_trackContainerView->allowRubberband() == true && pos.x() > widgetTotal)
	{
		QWidget::mouseMoveEvent( me );
	}
	else if( m_action == Action::Move )
	{
		// look which track-widget the mouse-cursor is over
		const int yPos =
			m_trackContainerView->contentWidget()->mapFromGlobal(globalPosition(me)).y();
		const TrackView * trackAtY = m_trackContainerView->trackViewAt( yPos );

		// debug code
		//	qDebug( "y position %d", yPos );

		// gui-1129: over a folder row the drag aims at the folder (releasing there moves the track in)
		// instead of swapping past it; the row's far quarter still swaps, so a track can pass a folder.
		m_dropFolderId = -1;
		// a track-widget not equal to ourself?
		if (trackAtY != nullptr && trackAtY != this && !aimAtFolder(trackAtY, globalPosition(me), pos.y() < 0))
		{
			// then move us up/down there!
			if (pos.y() < 0)
			{
				m_trackContainerView->moveTrackViewUp( this );
			}
			else
			{
				m_trackContainerView->moveTrackViewDown( this );
			}
		}
	}
	else if( m_action == Action::Resize )
	{
		resizeToHeight(pos.y());
	}

	if( laneHeight() < scaledPixels(DEFAULT_TRACK_HEIGHT) )
	{
		setToolTip(m_track->m_name);
	}
}



/*! \brief Handle a mouse release event on this track View.
 *
 *  \param me the MouseEvent to handle.
 */
void TrackView::mouseReleaseEvent( QMouseEvent * me )
{
	m_action = Action::None;
	while( QApplication::overrideCursor() != nullptr )
	{
		QApplication::restoreOverrideCursor();
	}
	m_trackOperationsWidget.update();

	QWidget::mouseReleaseEvent( me );
}

void TrackView::wheelEvent(QWheelEvent* we)
{
	// Note: we add the values because one of them will be 0. If the alt modifier
	// is pressed x is non-zero and otherwise y.
	const int deltaY = we->angleDelta().x() + we->angleDelta().y();
	int const direction = deltaY < 0 ? -1 : 1;

	auto const modKeys = we->modifiers();
	int stepSize = modKeys == (Qt::ControlModifier | Qt::AltModifier) ? 1 : modKeys == (Qt::ShiftModifier | Qt::AltModifier) ? 5 : 0;

	if (stepSize != 0)
	{
		resizeToHeight(height() + stepSize * direction);
		we->accept();
		return;
	}
	we->ignore();
}




/*! \brief Repaint this track View.
 *
 *  \param pe the PaintEvent to start.
 */
void TrackView::paintEvent( QPaintEvent * pe )
{
	QStyleOption opt;
	opt.initFrom( this );
	QPainter p( this );
	style()->drawPrimitive( QStyle::PE_Widget, &opt, &p, this );
	const int spacer = spacerPixels();
	if (spacer > 0) { paintSpacer(p, QRect(0, height() - spacer, width(), spacer), TrackSpacers::instance().spacer(m_track->id()).label); }
}




/*! \brief Create a Clip View in this track View.
 *
 *  \param clip the Clip to create the view for.
 *  \todo is this a good description for what this method does?
 */
void TrackView::createClipView( Clip * clip )
{
	ClipView * tv = clip->createView( this );
	if( clip->getSelectViewOnCreate() == true )
	{
		tv->setSelected( true );
	}
	clip->selectViewOnCreate( false );
}




void TrackView::muteChanged()
{
	FadeButton * indicator = getActivityIndicator();
	if (indicator) { setIndicatorMute(indicator, m_track->m_mutedModel.value()); }
}


void TrackView::onTrackGripGrabbed()
{
	m_action = Action::Move;
	m_dropFolderId = -1;
}

void TrackView::onTrackGripReleased()
{
	m_action = Action::None;
	const int folderId = m_dropFolderId;
	m_dropFolderId = -1;
	if (folderId >= 0) { dropIntoFolder(folderId); }
}

/*! The folder under the pointer takes the drag when it is a folder this track is not in and may join (not
 *  itself, not one of its own descendants), and the pointer is not in the row's far quarter - the quarter
 *  the drag reaches last, which still swaps the track past the folder. */
bool TrackView::aimAtFolder(const TrackView* under, const QPoint& global, bool movingUp)
{
	const auto* folder = dynamic_cast<const TrackFolder*>(under->getTrack());
	if (folder == nullptr || m_track->parentFolder() == folder || !folder->canHold(m_track, nullptr)) { return false; }
	const int y = under->mapFromGlobal(global).y();
	const bool farSide = movingUp ? y < under->height() / 4 : y >= under->height() * 3 / 4;
	if (farSide) { return false; }
	m_dropFolderId = folder->id();
	return true;
}

namespace
{

//! True when @a track sits somewhere under @a folder: in it, or in a folder that is.
bool isInside(const Track* track, const TrackFolder* folder)
{
	for (const TrackFolder* up = track->parentFolder(); up != nullptr; up = up->parentFolder())
	{
		if (up == folder) { return true; }
	}
	return false;
}

//! The index @a track takes to sit just under @a folder's last descendant (or under the folder when it has
//! none), counted in @a list with @a track left out - the index moveTrackToIndex wants.
int indexUnderFolder(const TrackContainer::TrackList& list, const Track* track, const TrackFolder* folder)
{
	int target = 0;
	int index = 0;
	for (const Track* each : list)
	{
		if (each == track) { continue; }
		++index;
		if (each == folder || isInside(each, folder)) { target = index; }
	}
	return target;
}

/*! One direction of a drop into a folder, by id (an undo step never holds a Track* - AGENTS.md): the track
 *  @a id joins the folder @a folderId (-1 = the root) and its row moves to @a index. The model moves first,
 *  unjournalled (moveTrackToIndex); the song editor's row then follows through moveTrackView, whose
 *  TrackContainer::moveTrack finds the model already there and records nothing (placeRowView's pattern). */
void applyFolderDrop(int id, int folderId, int index)
{
	Track* track = control::trackWithId(id);
	if (track == nullptr) { return; }
	track->setParentFolder(dynamic_cast<TrackFolder*>(control::trackWithId(folderId)));
	control::moveTrackToIndex(track, index);
	SongEditorWindow* window = getGUI() != nullptr ? getGUI()->songEditor() : nullptr;
	SongEditor* editor = window != nullptr ? window->m_editor : nullptr;
	if (editor == nullptr) { return; }
	for (TrackView* view : editor->trackViews())
	{
		if (view->getTrack() == track) { editor->moveTrackView(view, index); break; }
	}
}

} // namespace

/*! The drag ended on a folder: the track joins it and its row moves to just under the folder's last
 *  descendant, so the child sits under the folder row. Both are one undo step; undo puts the row back where
 *  the drag left it and the track back in the folder it was in. Rows the drag swapped on the way were
 *  journalled as their own steps already. */
void TrackView::dropIntoFolder(int folderId)
{
	Song* song = Engine::getSong();
	auto* folder = dynamic_cast<TrackFolder*>(control::trackWithId(folderId));
	if (song == nullptr || folder == nullptr || m_track->trackContainer() != song
		|| !folder->canHold(m_track, nullptr)) { return; }
	const int id = m_track->id();
	const int previous = m_track->parentFolder() != nullptr ? m_track->parentFolder()->id() : -1;
	const int from = control::trackIndexIn(song, m_track);
	const int to = indexUnderFolder(song->tracks(), m_track, folder);
	control::addUndoStep([id, previous, from] { applyFolderDrop(id, previous, from); },
		[id, folderId, to] { applyFolderDrop(id, folderId, to); });
	applyFolderDrop(id, folderId, to);
	song->setModified();
}



void TrackView::setIndicatorMute(FadeButton* indicator, bool muted)
{
	indicator->setMuted(muted);
}


void TrackView::resizeToHeight(int h)
{
	// @a h is the whole row; the track keeps the part above its spacer (WF-107), set before the realign
	// that lays the row out from it.
	const int spacer = spacerPixels();
	const int minimum = std::max(scaledPixels(MINIMAL_TRACK_HEIGHT), trackLaneHeight());
	setFixedHeight(std::max(h - spacer, minimum) + spacer);
	m_track->setHeight(unscaledPixels(height() - spacer));
	m_trackContainerView->realignTracks();
}


} // namespace lmms::gui
