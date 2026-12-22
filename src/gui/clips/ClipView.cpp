/*
 * ClipView.cpp - implementation of ClipView class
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

#include "ClipView.h"

#include "ArrangementEdits.h"
#include "ArrangerClipKeys.h"
#include "ArrangerEditPreview.h"
#include "ArrangerOverlays.h"

#include <cstdint>
#include <limits>
#include <set>
#include <cassert>

#include <QKeyEvent>
#include <QMenu>
#include <QPointer>
#include <QMouseEvent>
#include <QPainter>
#include <QSet>

#include "AutomationClip.h"
#include "ClipLinks.h"
#include "ClipLockFeedback.h"
#include "Clipboard.h"
#include "ColorChooser.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DataFile.h"
#include "DesignTokens.h"
#include "DeprecationHelper.h"
#include "ClipGroupEdits.h"
#include "EditLocks.h"
#include "Engine.h"
#include "embed.h"
#include "GuiApplication.h"
#include "KeyboardShortcuts.h"
#include "lmms_math.h"
#include "MidiClipView.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "SampleFrameEdits.h"
#include "Song.h"
#include "SongEditor.h"
#include "ArrangerFileDrop.h"
#include "StringPairDrag.h"
#include "TextFloat.h"
#include "TrackContainer.h"
#include "TrackContainerView.h"
#include "TrackView.h"

namespace lmms::gui
{


//! The default width of the resize grip in pixels
constexpr int RESIZE_GRIP_WIDTH = 8;
//! The maximum fraction of the clip width that the resize grip is allowed to take up
constexpr float RESIZE_GRIP_MAX_WIDTH_FRACTION = 0.1f;


/*! A pointer for that text bubble used when moving segments, etc.
 *
 * In a number of situations, LMMS displays a floating text bubble
 * beside the cursor as you move or resize elements of a track about.
 * This pointer keeps track of it, as you only ever need one at a time.
 */
TextFloat * ClipView::s_textFloat = nullptr;

namespace
{

//! 0.5.0 theme 2: where the grid line a move snapped to lies - the clip's snap point, its start or its
//! end, whichever is on the grid (its start when none is: the move kept an off-grid offset).
tick_t gridLineOf(tick_t start, const Clip* clip, float snapBars)
{
	const auto step = std::max<tick_t>(1, static_cast<tick_t>(std::lround(snapBars * TimePos::ticksPerBar())));
	const tick_t snapPoint = std::max(0, clip->clipEdits().snapTicks);
	const std::int64_t wideStart = start;
	for (const std::int64_t candidate : {wideStart + snapPoint, wideStart, wideStart + clip->length().getTicks()})
	{
		if (candidate < std::numeric_limits<tick_t>::min() || candidate > std::numeric_limits<tick_t>::max()) { continue; }
		if (candidate % step == 0) { return static_cast<tick_t>(candidate); }
	}
	return start;
}

//! How many of @a objects are clip views of locked clips (EditLocks).
int lockedAmong(const QVector<selectableObject*>& objects)
{
	return static_cast<int>(std::count_if(objects.begin(), objects.end(), [](selectableObject* object) {
		auto* view = dynamic_cast<ClipView*>(object);
		return view != nullptr && EditLocks::instance().locks(view->getClip());
	}));
}


//! A drop whose crossfade could not be made (a clip too short for it) says so; nothing when \a skipped is empty.
void announceSkippedOverlap(const QString& skipped)
{
	if (skipped.isEmpty()) { return; }
	TextFloat::displayMessage(ClipView::tr("Crossfade not made"), ClipView::tr("The overlap was left as it was: %1").arg(skipped),
		embed::getIconPixmap("hint"), 4000);
}

/*! The muted tone of \a color: its hue kept, its saturation quartered and its value darkened by
 *  \a darker - the treatment a clip's own colour already gets, so that a muted clip reads muted
 *  whichever background it would otherwise be painted in. An achromatic colour has no hue to keep
 *  (hsvHue() is -1) and is only darkened, which is also what keeps setHsv() in range. */
QColor mutedTone(const QColor& color, int darker)
{
	QColor muted = color;
	if (muted.hsvHue() >= 0) { muted.setHsv(muted.hsvHue(), muted.hsvSaturation() / 4, muted.value()); }
	return muted.darker(darker);
}

} // namespace


/*! \brief Create a new ClipView
 *
 *  Creates a new clip view for the given clip in the given track view.
 *
 * \param _clip The clip to be displayed
 * \param _tv  The track view that will contain the new object
 */
ClipView::ClipView( Clip * clip,
							TrackView * tv ) :
	selectableObject( tv->getTrackContentWidget() ),
	ModelView( nullptr, this ),
	m_trackView( tv ),
	m_initialClipPos( TimePos(0) ),
	m_initialClipEnd( TimePos(0) ),
	m_clip( clip ),
	m_action( Action::None ),
	m_initialMousePos( QPoint( 0, 0 ) ),
	m_initialMouseGlobalPos( QPoint( 0, 0 ) ),
	m_initialOffsets( QHash<Clip *, TimePos>() ),
	m_hint( nullptr ),
	m_mutedColor( 0, 0, 0 ),
	m_mutedBackgroundColor( 0, 0, 0 ),
	m_selectedColor( 0, 0, 0 ),
	m_textColor( 0, 0, 0 ),
	m_textShadowColor( 0, 0, 0 ),
	m_patternClipBackground( 0, 0, 0 ),
	m_gradient( true ),
	m_markerColor(0, 0, 0),
	m_needsUpdate( true )
{
	if( s_textFloat == nullptr )
	{
		s_textFloat = new TextFloat;
		s_textFloat->setPixmap( embed::getIconPixmap( "clock" ) );
	}

	setAttribute( Qt::WA_DeleteOnClose, true );
	setFocusPolicy( Qt::StrongFocus );
	setCursor(Qt::PointingHandCursor);
	move( 0, 0 );
	show();

	const int contentHeight = tv->getTrackContentWidget()->height() - 1;
	setFixedHeight(tokens::accessibleMode() ? std::min(tokens::targetSize(), contentHeight) : contentHeight);
	setAcceptDrops( true );
	setMouseTracking( true );

	connect( m_clip, SIGNAL(lengthChanged()),
			this, SLOT(updateLength()));
	connect(getGUI()->songEditor()->m_editor, &SongEditor::pixelsPerBarChanged, this, &ClipView::updateLength);
	connect( m_clip, SIGNAL(positionChanged()),
			this, SLOT(updatePosition()));
	connect( m_clip, SIGNAL(destroyedClip()), this, SLOT(close()));
	setModel( m_clip );
	connect(m_clip, SIGNAL(colorChanged()), this, SLOT(update()));

	connect(m_trackView->getTrack(), &Track::colorChanged, this, [this]
	{
		// redraw if clip uses track color
		if (!m_clip->color().has_value()) { update(); }
	});

	m_trackView->getTrackContentWidget()->addClipView( this );
	updateLength();
	updatePosition();
}




/*! \brief Destroy a ClipView
 *
 *  Destroys the given ClipView.
 *
 */
ClipView::~ClipView()
{
	delete m_hint;
	// we have to give our track-container the focus because otherwise the
	// op-buttons of our track-widgets could become focus and when the user
	// presses space for playing song, just one of these buttons is pressed
	// which results in unwanted effects
	m_trackView->trackContainerView()->setFocus();
}


/*! \brief Update a ClipView
 *
 *  Clip's get drawn only when needed,
 *  and when a Clip is updated,
 *  it needs to be redrawn.
 *
 */
void ClipView::update()
{
	if( fixedClips() )
	{
		updateLength();
	}
	m_needsUpdate = true;
	cliplocks::syncBadge(this);  // 0.5.0 theme 2: a locked clip wears a padlock
	selectableObject::update();
}



/*! \brief Does this ClipView have a fixed Clip?
 *
 *  Returns whether the containing trackView has fixed
 *  Clips.
 *
 * \todo In what circumstance are they fixed?
 */
bool ClipView::fixedClips()
{
	return m_trackView->trackContainerView()->fixedClips();
}



// The CSS theming qproperty accessors and needsUpdate live in ClipViewTheme.cpp (0.5.0, moved for
// the file-length ratchet; unchanged).

/*! \brief Close a ClipView
 *
 *  Closes a ClipView by asking the track
 *  view to remove us and then asking the QWidget to close us.
 *
 * \return Boolean state of whether the QWidget was able to close.
 */
bool ClipView::close()
{
	m_trackView->getTrackContentWidget()->removeClipView( this );
	return QWidget::close();
}




/*! \brief Removes a ClipView from its track view.
 *
 *  Like the close() method, this asks the track view to remove this
 *  ClipView.  However, the clip is
 *  scheduled for later deletion rather than closed immediately.
 *
 */
void ClipView::remove()
{
	// 0.5.0 ED-043: in a ripple mode the gap the clip leaves closes (arrangement::Modes).
	Track* track = m_trackView->getTrack();
	const auto ripple = arrangement::modes().ripple;
	const tick_t start = m_clip->startPosition().getTicks();
	const tick_t length = m_clip->length().getTicks();
	arrangement::checkpointForDelete(track, ripple);

	// delete ourself
	close();

	if (m_clip->getTrack())
	{
		auto guard = Engine::audioEngine()->requestChangesGuard();
		m_clip->getTrack()->removeClip(m_clip);
	}

	// TODO: Clip::~Clip should not be responsible for removing the Clip from the Track.
	// One would expect that a call to Track::removeClip would already do that for you, as well
	// as actually deleting the Clip with the deleteLater function. That being said, it shouldn't
	// be possible to make a Clip without a Track (i.e., Clip::getTrack is never nullptr).
	m_clip->deleteLater();
	arrangement::rippleAfterDelete(track, start, length, ripple);

	m_trackView->update();
}




/*! \brief Updates a ClipView's length
 *
 *  If this ClipView has a fixed Clip, then we must
 *  keep the width of our parent.  Otherwise, calculate our width from
 *  the clip's length in pixels adding in the border.
 *
 */
void ClipView::updateLength()
{
	if( fixedClips() )
	{
		setFixedWidth( parentWidget()->width() );
	}
	else
	{
		// this std::max function is needed for clips that do not start or end on the beat, otherwise, they "disappear" when zooming to min 
		// 3 is the minimum width needed to make a clip visible; accessible mode makes the clip a touch target.
		const int minimum = tokens::accessibleMode() ? tokens::targetSize() : 3;
		setFixedWidth(std::max(static_cast<int>(m_clip->length() * pixelsPerBar() / TimePos::ticksPerBar() + 1), minimum));
	}
	m_trackView->trackContainerView()->update();
}




/*! \brief Updates a ClipView's position.
 *
 *  Ask our track view to change our position.  Then make sure that the
 *  track view is updated in case this position has changed the track
 *  view's length.
 *
 */
void ClipView::updatePosition()
{
	m_trackView->getTrackContentWidget()->changePosition();
	// moving a Clip can result in change of song-length etc.,
	// therefore we update the track-container
	m_trackView->trackContainerView()->update();
}

void ClipView::selectColor()
{
	// Get a color from the user
	const auto newColor = ColorChooser{this}
		.withPalette(ColorChooser::Palette::Track)
		->getColor(m_clip->color().value_or(palette().window().color()));
	if (newColor.isValid()) { setColor(newColor); }
}

void ClipView::randomizeColor()
{
	setColor(ColorChooser::getPalette(ColorChooser::Palette::Mixer)[fastRand(48)]);
}

void ClipView::resetColor()
{
	setColor(std::nullopt);
}

/*! \brief Change color of all selected clips
 *
 *  \param color The new color.
 */
void ClipView::setColor(const std::optional<QColor>& color)
{
	auto selectedClips = getClickedClips();
	// 0.5.0 theme 2 (Luna cluster 5578): recoloring edits the clip, so a locked one keeps its color.
	int kept = 0;
	// One checkpoint for every clip that will change, linked members included (r3-clips); a clip that
	// already has the color is not an edit, so it is neither checkpointed nor marks the song modified.
	QVector<JournallingObject*> toCheckpoint;
	QSet<Clip*> checkpointed;
	for (auto clipv : selectedClips)
	{
		Clip* clip = clipv->getClip();
		if (EditLocks::instance().locks(clip) || clip->color() == color) { continue; }
		const QVector<Clip*> members = clip->linkId() > 0 ? ClipLinks::groupOf(clip) : QVector<Clip*>{clip};
		for (Clip* member : members)
		{
			if (!checkpointed.contains(member))
			{
				checkpointed.insert(member);
				toCheckpoint.append(member);
			}
		}
	}
	if (ProjectJournal* journal = Engine::projectJournal(); journal != nullptr && !toCheckpoint.isEmpty())
	{
		journal->addJournalCheckPoint(toCheckpoint);
	}

	bool colorChanged = false;
	for (auto clipv : selectedClips)
	{
		auto clip = clipv->getClip();
		if (EditLocks::instance().locks(clip)) { ++kept; continue; }
		if (clip->color() == color) { continue; }
		clip->setColor(color);
		clipv->update();
		colorChanged = true;
	}
	cliplocks::announceKept(kept);

	if (colorChanged) { Engine::getSong()->setModified(); }
}


int ClipView::resizeGripWidth() const
{
	const int clipWidth = m_clip->length() * pixelsPerBar() / TimePos::ticksPerBar();
	return std::clamp(static_cast<int>(std::round(RESIZE_GRIP_MAX_WIDTH_FRACTION * clipWidth)), 1, RESIZE_GRIP_WIDTH);
}



/*! \brief Change the ClipView's display when something
 *  being dragged enters it.
 *
 *  We need to notify Qt to change our display if something being
 *  dragged has entered our 'airspace'.
 *
 * \param dee The QDragEnterEvent to watch.
 */
void ClipView::dragEnterEvent( QDragEnterEvent * dee )
{
	TrackContentWidget * tcw = getTrackView()->getTrackContentWidget();
	TimePos clipPos{m_clip->startPosition()};

	// A file from a plug-in editor or the desktop lands on the lane under this clip (0.5.0 L04, Q050-031).
	if (arrangerdrop::carriesFile(dee->mimeData()))
	{
		dee->acceptProposedAction();
		return;
	}

	if( tcw->canPasteSelection( clipPos, dee ) == false )
	{
		dee->ignore();
	}
	else
	{
		StringPairDrag::processDragEnterEvent( dee, "clip_" +
					QString::number( static_cast<int>(m_clip->getTrack()->type()) ) );
	}
}




/*! \brief Handle something being dropped on this ClipObjectView.
 *
 *  When something has been dropped on this ClipView, and
 *  it's a clip, then use an instance of our dataFile reader
 *  to take the xml of the clip and turn it into something
 *  we can write over our current state.
 *
 * \param de The QDropEvent to handle.
 */
void ClipView::dropEvent( QDropEvent * de )
{
	if (arrangerdrop::carriesFile(de->mimeData()))
	{
		TrackContentWidget * lane = getTrackView()->getTrackContentWidget();
		if (lane->dropFile(de->mimeData(), mapTo(lane, position(de)).x(), arrangerdrop::dropModifiers(de))) { de->acceptProposedAction(); }
		else { de->ignore(); }
		return;
	}

	QString type = StringPairDrag::decodeKey( de );
	QString value = StringPairDrag::decodeValue( de );

	// Track must be the same type to paste into
	if( type != ( "clip_" + QString::number( static_cast<int>(m_clip->getTrack()->type()) ) ) )
	{
		return;
	}

	// Defer to rubberband paste if we're in that mode
	if( m_trackView->trackContainerView()->allowRubberband() == true )
	{
		TrackContentWidget * tcw = getTrackView()->getTrackContentWidget();
		TimePos clipPos{m_clip->startPosition()};

		if( tcw->pasteSelection( clipPos, de ) == true )
		{
			de->accept();
		}
		return;
	}

	// Don't allow pasting a clip into itself.
	QObject* qwSource = de->source();
	if( qwSource != nullptr &&
	    dynamic_cast<ClipView *>( qwSource ) == this )
	{
		return;
	}

	// Copy state into existing clip
	DataFile dataFile( value.toUtf8() );
	TimePos pos = m_clip->startPosition();
	QDomElement clips = dataFile.content().firstChildElement("clips");
	m_clip->restoreState( clips.firstChildElement().firstChildElement() );
	m_clip->movePosition( pos );
	AutomationClip::resolveAllIDs();
	de->accept();
}




/* @brief Chooses the correct cursor to be displayed on the widget
 *
 * @param me The QMouseEvent that is triggering the cursor change
 */
void ClipView::updateCursor(QMouseEvent * me)
{
	const auto posX = position(me).x();

	// If we are at the edges, use the resize cursor
	if (!me->buttons() && m_clip->manuallyResizable() && !isSelected()
		&& ((posX >= width() - resizeGripWidth()) || (posX < resizeGripWidth())))
	{
		setCursor(Qt::SizeHorCursor);
	}
	// If we are in the middle on knife mode, use the knife cursor
	else if (m_trackView->trackContainerView()->knifeMode() && !isSelected())
	{
		setCursor(Qt::SplitHCursor);
	}
	// If we are in the middle in any other mode, use the hand cursor
	else { setCursor(Qt::PointingHandCursor); }
}




/*! \brief Create a DataFile suitable for copying multiple clips.
 *
 *	Clips in the vector are written to the "clips" node in the
 *  DataFile.  The ClipView's initial mouse position is written
 *  to the "initialMouseX" node in the DataFile.  When dropped on a track,
 *  this is used to create copies of the Clips.
 *
 * \param clips The trackContectObjects to save in a DataFile
 */
DataFile ClipView::createClipDataFiles(
    				const QVector<ClipView *> & clipViews) const
{
	Track * t = m_trackView->getTrack();
	TrackContainer * tc = t->trackContainer();
	DataFile dataFile( DataFile::Type::DragNDropData );
	QDomElement clipParent = dataFile.createElement("clips");

	for (const auto& clipView : clipViews)
	{
		// Insert into the dom under the "clips" element
		Track* clipTrack = clipView->m_trackView->getTrack();
		const auto trackIt = std::find(tc->tracks().begin(), tc->tracks().end(), clipTrack);
		assert(trackIt != tc->tracks().end());
		int trackIndex = std::distance(tc->tracks().begin(), trackIt);
		QDomElement clipElement = dataFile.createElement("clip");
		clipElement.setAttribute( "trackIndex", trackIndex );
		clipElement.setAttribute( "trackType", static_cast<int>(clipTrack->type()) );
		clipElement.setAttribute( "trackName", clipTrack->name() );
		clipView->m_clip->saveState(dataFile, clipElement);
		clipParent.appendChild( clipElement );
	}

	dataFile.content().appendChild( clipParent );

	// Add extra metadata needed for calculations later

	const auto initialTrackIt = std::find(tc->tracks().begin(), tc->tracks().end(), t);
	if (initialTrackIt == tc->tracks().end())
	{
		printf("Failed to find selected track in the TrackContainer.\n");
		return dataFile;
	}

	const int initialTrackIndex = std::distance(tc->tracks().begin(), initialTrackIt);
	QDomElement metadata = dataFile.createElement( "copyMetadata" );
	// initialTrackIndex is the index of the track that was touched
	metadata.setAttribute( "initialTrackIndex", initialTrackIndex );
	metadata.setAttribute( "trackContainerId", tc->id() );
	// grabbedClipPos is the pos of the bar containing the Clip we grabbed
	metadata.setAttribute( "grabbedClipPos", m_clip->startPosition() );

	dataFile.content().appendChild( metadata );

	return dataFile;
}

void ClipView::paintTextLabel(QString const & text, QPainter & painter)
{
	if (text.trimmed() == "")
	{
		return;
	}

	painter.setRenderHint( QPainter::TextAntialiasing );

	QFont labelFont = this->font();
	labelFont.setHintingPreference( QFont::PreferFullHinting );
	painter.setFont( labelFont );

	const int textTop = BORDER_WIDTH + 1;
	const int textLeft = BORDER_WIDTH + 3;

	QFontMetrics fontMetrics(labelFont);
	QString elidedClipName = fontMetrics.elidedText(text, Qt::ElideMiddle, width() - 2 * textLeft);

	if (elidedClipName.length() < 2)
	{
		elidedClipName = text.trimmed();
	}

	painter.fillRect(QRect(0, 0, fontMetrics.horizontalAdvance(elidedClipName) + 8, fontMetrics.height() + 2 * textTop), textBackgroundColor());

	int const finalTextTop = textTop + fontMetrics.ascent();
	painter.setPen(textShadowColor());
	painter.drawText( textLeft + 1, finalTextTop + 1, elidedClipName );
	painter.setPen( textColor() );
	painter.drawText( textLeft, finalTextTop, elidedClipName );
}

/*! \brief Tab / Shift+Tab on a focused clip are the arranger's keys, not focus traversal.
 *
 *  A click on a clip focuses it (setFocusPolicy(Qt::StrongFocus) above) and QWidget::event takes Tab/Backtab for
 *  focusNextPrevChild before keyPressEvent, so the key is offered to the arranger here first (ArrangerClipKeys.h):
 *  with a clip focused, Tab moves the play position through the transients instead of leaving the arranger.
 *
 * \param event The event to handle.
 */
bool ClipView::event( QEvent * event )
{
	if( event->type() == QEvent::KeyPress )
	{
		auto songEditor = dynamic_cast<SongEditor *>( m_trackView->trackContainerView() );
		if( songEditor != nullptr && arrangerkeys::handleTransientKey( songEditor, static_cast<QKeyEvent *>( event ) ) )
		{
			event->accept();
			return true;
		}
	}
	return QWidget::event( event );
}

/*! \brief Handle a mouse press on this ClipView.
 *
 *  Handles the various ways in which a ClipView can be
 *  used with a click of a mouse button.
 *
 *  * If our container supports rubber band selection then handle
 *    selection events.
 *  * or if shift-left button, add this object to the selection
 *  * or if ctrl-left button, start a drag-copy event
 *  * or if just plain left button, resize if we're resizeable
 *  * or if ctrl-middle button, mute the clip
 *  * or if middle button, maybe delete the clip.
 *
 * \param me The QMouseEvent to handle.
 */
void ClipView::mousePressEvent( QMouseEvent * me )
{
	// Q050-255: a plain click on a clip is a new selection; Ctrl+click keeps the summary clips beside it.
	if (me->button() == Qt::LeftButton && !(me->modifiers() & KBD_COPY_MODIFIER)) { FolderSpanSelection::instance().clear(); }
	// 0.5.0 ED-010: with the arranger's smart tool, a press in a clip's upper half draws a range.
	auto* overlay = m_trackView->trackContainerView()->findChild<ArrangerRangeOverlay*>();
	if (overlay != nullptr && overlay->tool() == ArrangerRangeOverlay::Tool::Smart && me->button() == Qt::LeftButton
		&& position(me).y() < height() / 2)
	{
		overlay->beginRangeFrom(mapToGlobal(position(me)));
		return;
	}
	// 0.5.0 L12 (WF-044): a locked clip (or a clip of a locked track) is not moved, resized or deleted by the mouse;
	// 0.5.0 theme 2: it is still selected, for inspection, and an edit tried on it says why it is refused.
	if (EditLocks::instance().locks(m_clip) && me->button() != Qt::RightButton)
	{
		if (me->button() == Qt::LeftButton) { pressLocked(me); }
		return;
	}
	const auto pos = position(me);

	// Right now, active is only used on right/mid clicks actions, so we use a ternary operator
	// to avoid the overhead of calling getClickedClips when it's not used
	auto active = me->button() == Qt::LeftButton
		? QVector<ClipView *>()
		: getClickedClips();

	setInitialPos(pos);
	setInitialOffsets();
	if( !fixedClips() && me->button() == Qt::LeftButton )
	{
		const bool knifeMode = m_trackView->trackContainerView()->knifeMode();

		if (me->modifiers() & KBD_COPY_MODIFIER && !knifeMode)
		{
			if( isSelected() )
			{
				m_action = Action::CopySelection;
			}
			else
			{
				m_action = Action::ToggleSelected;
			}
		}
		else
		{
			if( isSelected() )
			{
				m_action = Action::MoveSelection;
			}
			else
			{
				getGUI()->songEditor()->m_editor->selectAllClips( false );
				m_clip->addJournalCheckPoint();

				// Action::Move, Action::Resize and Action::ResizeLeft
				// Action::Split action doesn't disable Clip journalling
				if (m_action == Action::Move || m_action == Action::Resize || m_action == Action::ResizeLeft)
				{
					m_clip->setJournalling(false);
				}

				setInitialPos(pos);
				setInitialOffsets();

				if (!m_clip->manuallyResizable() && !knifeMode)
				{	// Always move clips that can't be manually resized
					m_action = Action::Move;
					setCursor( Qt::SizeAllCursor );
				}
				else if (pos.x() >= width() - resizeGripWidth())
				{
					m_action = Action::Resize;
					setCursor( Qt::SizeHorCursor );
				}
				else if (pos.x() < resizeGripWidth())
				{
					m_action = Action::ResizeLeft;
					setCursor( Qt::SizeHorCursor );
				}
				else if (knifeMode)
				{
					m_action = Action::Split;
					setCursor(Qt::SplitHCursor);
					setMarkerPos( knifeMarkerPos( me ) );
					setMarkerEnabled( true );
					update();
				}
				else
				{
					m_action = Action::Move;
					setCursor( Qt::SizeAllCursor );
				}

				if( m_action == Action::Move )
				{
					s_textFloat->setTitle( tr( "Current position" ) );
					s_textFloat->setText( QString( "%1:%2" ).
						arg( m_clip->startPosition().getBar() + 1 ).
						arg( m_clip->startPosition().getTicks() %
								TimePos::ticksPerBar() ) );
				}
				else if( m_action == Action::Resize || m_action == Action::ResizeLeft )
				{
					s_textFloat->setTitle( tr( "Current length" ) );
					s_textFloat->setText( tr( "%1:%2 (%3:%4 to %5:%6)" ).
							arg( m_clip->length().getBar() ).
							arg( m_clip->length().getTicks() %
									TimePos::ticksPerBar() ).
							arg( m_clip->startPosition().getBar() + 1 ).
							arg( m_clip->startPosition().getTicks() %
									TimePos::ticksPerBar() ).
							arg( m_clip->endPosition().getBar() + 1 ).
							arg( m_clip->endPosition().getTicks() %
									TimePos::ticksPerBar() ) );
				}
				// s_textFloat->reparent( this );
				// setup text-float as if Clip was already moved/resized
				s_textFloat->moveGlobal( this, QPoint( width() + 2, height() + 2) );
				if ( m_action != Action::Split) { s_textFloat->show(); }
			}

			// Null it at once: showing a top-level float can deliver the matching release before this press
			// returns (a platform flushes its window events when a window appears), and that release deletes
			// m_hint again - a double free that corrupted the heap on a click in the Terra harness.
			delete m_hint;
			m_hint = nullptr;
			QString hint;
			if (m_action == Action::Move || m_action == Action::MoveSelection)
			{
				hint = tr("Press <%1> and drag to make a copy.");
			}
			else if (m_action == Action::Split)
			{
				hint = dynamic_cast<MidiClipView*>(this)
					? tr("Press <%1> or <Alt> for unquantized splitting.\nPress <Shift> for destructive splitting.")
					: tr("Press <%1> or <Alt> for unquantized splitting.");
			}
			else
			{
				hint = tr("Press <%1> or <Alt> for unquantized resizing.");
			}
			m_hint = TextFloat::displayMessage( tr( "Hint" ), hint.arg(UI_COPY_KEY),
					embed::getIconPixmap( "hint" ), 0 );
		}
	}
	else if( me->button() == Qt::RightButton )
	{
		if( me->modifiers() & Qt::ControlModifier )
		{
			toggleMute( active );
		}
		else if( me->modifiers() & Qt::ShiftModifier && !fixedClips() )
		{
			remove( active );
		}
		if (m_action == Action::Split)
		{
			m_action = Action::None;
			setMarkerEnabled(false);
			update();
		}
	}
	else if( me->button() == Qt::MiddleButton )
	{
		if( me->modifiers() & Qt::ControlModifier )
		{
			toggleMute( active );
		}
		else if( !fixedClips() )
		{
			remove( active );
		}
	}
}




/*! \brief Handle a mouse movement (drag) on this ClipView.
 *
 *  Handles the various ways in which a ClipView can be
 *  used with a mouse drag.
 *
 *  * If in move mode, move ourselves in the track,
 *  * or if in move-selection mode, move the entire selection,
 *  * or if in resize mode, resize ourselves,
 *  * otherwise ???
 *
 * \param me The QMouseEvent to handle.
 * \todo what does the final else case do here?
 */
void ClipView::mouseMoveEvent( QMouseEvent * me )
{
	if (refuseLockedDrag(me)) { return; }
	if( m_action == Action::CopySelection || m_action == Action::ToggleSelected )
	{
		if( mouseMovedDistance( me, 2 ) == true )
		{
			QVector<ClipView *> clipViews;
			if( m_action == Action::CopySelection )
			{
				// Collect all selected Clips
				QVector<selectableObject *> so =
					m_trackView->trackContainerView()->selectedObjects();
				for (const auto& selectedClip : so)
				{
					auto clipv = dynamic_cast<ClipView*>(selectedClip);
					if( clipv != nullptr )
					{
						clipViews.push_back( clipv );
					}
				}
			}
			else
			{
				getGUI()->songEditor()->m_editor->selectAllClips( false );
				clipViews.push_back( this );
			}
			// Clear the action here because mouseReleaseEvent will not get
			// triggered once we go into drag.
			m_action = Action::None;

			// Write the Clips to the DataFile for copying
			DataFile dataFile = createClipDataFiles( clipViews );

			// TODO -- thumbnail for all selected
			QPixmap thumbnail = grab().scaled(
				128, 128,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation );
			new StringPairDrag( QString( "clip_%1" ).arg(
								static_cast<int>(m_clip->getTrack()->type()) ),
								dataFile.toString(), thumbnail, this );
		}
	}

	if (me->modifiers() & KBD_COPY_MODIFIER)
	{
		delete m_hint;
		m_hint = nullptr;
	}

	const auto pos = position(me);
	const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
	if( m_action == Action::Move )
	{
		arrangement::SnapHit snap;
		TimePos newPos = draggedClipPos(me, &snap);
		m_clip->movePosition(newPos);
		newPos = m_clip->startPosition(); // Get the real position the Clip was dragged to for the label
		m_trackView->getTrackContentWidget()->changePosition();
		// 0.5.0 theme 2: the ghost, what the drop trims and the snap line, before the release.
		ArrangerEditPreview::showDrag(this, m_initialClipPos.getTicks(), snap);
		s_textFloat->setText( QString( "%1:%2" ).
				arg( newPos.getBar() + 1 ).
				arg( newPos.getTicks() %
						TimePos::ticksPerBar() ) );
		s_textFloat->moveGlobal( this, QPoint( width() + 2, height() + 2 ) );
	}
	else if( m_action == Action::MoveSelection )
	{
		// 1: Find the position we want to move the grabbed Clip to
		TimePos newPos = draggedClipPos( me );

		// 2: Handle moving the other selected Clips the same distance
		QVector<selectableObject *> so =
			m_trackView->trackContainerView()->selectedObjects();
		QVector<Clip *> clips; // List of selected clips
		int leftmost = 0; // Leftmost clip's offset from grabbed clip
		// Populate clips, find leftmost. Keyed by clip, not by position in the
		// selection: a mixed selection holds other selectableObjects that saved
		// no offset, so a positional index can pass the saved offsets.
		for( QVector<selectableObject *>::iterator it = so.begin();
							it != so.end(); ++it )
		{
			auto clipv = dynamic_cast<ClipView*>(*it);
			if( clipv == nullptr ) { continue; }
			clips.push_back( clipv->m_clip );
			const auto offset = m_initialOffsets.constFind( clipv->m_clip );
			if( offset != m_initialOffsets.constEnd() )
			{
				leftmost = std::min(leftmost, offset->getTicks());
			}
		}
		// Make sure the leftmost clip doesn't get moved to a negative position
		if ( newPos.getTicks() + leftmost < 0 ) { newPos = -leftmost; }

		for( QVector<Clip *>::iterator it = clips.begin();
							it != clips.end(); ++it )
		{
			const auto offset = m_initialOffsets.constFind( *it );
			if( offset == m_initialOffsets.constEnd() ) { continue; }
			// 0.5.0 theme 2: a locked clip in the selection stays where it is (said on the release).
			if (EditLocks::instance().locks(*it)) { continue; }
			( *it )->movePosition( newPos + *offset );
		}
	}
	else if( m_action == Action::Resize || m_action == Action::ResizeLeft )
	{
		const float snapSize = getGUI()->songEditor()->m_editor->getSnapSize();
		// Length in ticks of one snap increment
		const TimePos snapLength = TimePos( (int)(snapSize * TimePos::ticksPerBar()) );

		if( m_action == Action::Resize )
		{
			// The clip's new length
			TimePos l = static_cast<int>(pos.x() * TimePos::ticksPerBar() / ppb);

			// If the user is holding alt, or pressed ctrl after beginning the drag, don't quantize
			if ( unquantizedModHeld(me) )
			{	// We want to preserve this adjusted offset,
				// even if the user switches to snapping later
				setInitialPos( m_initialMousePos );
				// Don't resize to less than 1 tick
				m_clip->changeLength( qMax<int>( 1, l ) );
				m_clip->setAutoResize(false);
			}
			else if ( me->modifiers() & Qt::ShiftModifier )
			{	// If shift is held, quantize clip's end position
				TimePos end = TimePos( m_initialClipPos + l ).quantize( snapSize );
				// The end position has to be after the clip's start
				TimePos min = m_initialClipPos.quantize( snapSize );
				if ( min <= m_initialClipPos ) min += snapLength;
				m_clip->changeLength( qMax<int>(min - m_initialClipPos, end - m_initialClipPos) );
				m_clip->setAutoResize(false);
			}
			else
			{	// Otherwise, resize in fixed increments
				TimePos initialLength = m_initialClipEnd - m_initialClipPos;
				TimePos offset = TimePos( l - initialLength ).quantize( snapSize );
				// Don't resize to less than 1 tick
				auto min = TimePos(initialLength % snapLength);
				if (min < 1) min += snapLength;
				m_clip->changeLength( qMax<int>( min, initialLength + offset) );
				m_clip->setAutoResize(false);
			}
		}
		else
		{
			auto pClip = dynamic_cast<PatternClip*>(m_clip);

			const int x = mapToParent(pos).x() - m_initialMousePos.x();

			TimePos t = qMax( 0, (int)
								m_trackView->trackContainerView()->currentPosition() +
								static_cast<int>( x * TimePos::ticksPerBar() / ppb ) );

			if (!isResizableBeforeStart())
			{
				t = std::max(t, static_cast<TimePos>(m_clip->startPosition() + m_clip->startTimeOffset()));
			}

			if( unquantizedModHeld(me) )
			{	// We want to preserve this adjusted offset,
				// even if the user switches to snapping later
				setInitialPos( m_initialMousePos );
				//Don't resize to less than 1 tick
				t = qMin<int>( m_initialClipEnd - 1, t);
			}
			else if( me->modifiers() & Qt::ShiftModifier )
			{	// If shift is held, quantize clip's start position
				// Don't let the start position move past the end position
				TimePos max = m_initialClipEnd.quantize( snapSize );
				if ( max >= m_initialClipEnd ) max -= snapLength;
				t = qMin<int>( max, t.quantize( snapSize ) );
			}
			else
			{	// Otherwise, resize in fixed increments
				// Don't resize to less than 1 tick
				TimePos initialLength = m_initialClipEnd - m_initialClipPos;
				auto minLength = TimePos(initialLength % snapLength);
				if (minLength < 1) minLength += snapLength;
				TimePos offset = TimePos(t - m_initialClipPos).quantize( snapSize );
				t = qMin<int>( m_initialClipEnd - minLength, m_initialClipPos + offset );
			}

			TimePos positionOffset = m_clip->startPosition() - t;
			if (m_clip->length() + positionOffset >= 1)
			{
				m_clip->movePosition(t);
				m_clip->changeLength(m_clip->length() + positionOffset);
				if (pClip)
				{
					// Modulus the start time offset as we need it only for offsets
					// inside the pattern length. This is done to prevent a value overflow.
					// The start time offset may still become larger than the pattern length
					// whenever the pattern length decreases without a clip resize following.
					// To deal safely with it, always modulus before use.
					tick_t patternLength = Engine::patternStore()->lengthOfPattern(pClip->patternIndex())
							* TimePos::ticksPerBar();
					TimePos position = (pClip->startTimeOffset() + positionOffset) % patternLength;
					pClip->setStartTimeOffset(position);
				}
				else
				{
					m_clip->setStartTimeOffset(m_clip->startTimeOffset() + positionOffset);
				}
				m_clip->setAutoResize(false);
			}
		}
		s_textFloat->setText( tr( "%1:%2 (%3:%4 to %5:%6)" ).
				arg( m_clip->length().getBar() ).
				arg( m_clip->length().getTicks() %
						TimePos::ticksPerBar() ).
				arg( m_clip->startPosition().getBar() + 1 ).
				arg( m_clip->startPosition().getTicks() %
						TimePos::ticksPerBar() ).
				arg( m_clip->endPosition().getBar() + 1 ).
				arg( m_clip->endPosition().getTicks() %
						TimePos::ticksPerBar() ) );
		s_textFloat->moveGlobal( this, QPoint( width() + 2, height() + 2) );
	}
	else if( m_action == Action::Split )
	{
		setCursor(Qt::SplitHCursor);
		setMarkerPos(knifeMarkerPos(me));
		update();
	}
	// None of the actions above, we will just handle the cursor
	else { updateCursor(me); }
}




/*! \brief Handle a mouse release on this ClipView.
 *
 *  If we're in move or resize mode, journal the change as appropriate.
 *  Then tidy up.
 *
 * \param me The QMouseEvent to handle.
 */
void ClipView::mouseReleaseEvent( QMouseEvent * me )
{
	// If the Action::CopySelection was chosen as the action due to mouse movement,
	// it will have been cleared.  At this point Toggle is the desired action.
	// An active StringPairDrag will prevent this method from being called,
	// so a real Action::CopySelection would not have occurred.
	if( m_action == Action::CopySelection ||
	    ( m_action == Action::ToggleSelected && mouseMovedDistance( me, 2 ) == false ) )
	{
		setSelected( !isSelected() );
	}
	else if( m_action == Action::Move || m_action == Action::Resize || m_action == Action::ResizeLeft )
	{
		// 0.5.0 ED-021: with zero-crossing snap on, the dragged edge of a sample clip lands on a crossing.
		arrangement::snapEdgeToZeroCrossing(m_clip, m_action != Action::Move, m_action == Action::ResizeLeft);
		// TODO: Fix m_clip->setJournalling() consistency
		m_clip->setJournalling( true );
		// 0.5.0 ED-044: a clip dropped onto others trims or crossfades them, per the overlap mode;
		// 0.5.0 theme 2: not a locked one - the drop is refused, the clip goes back, and it says so.
		if (m_action == Action::Move)
		{
			ArrangerEditPreview::endDrag(this);
			const bool containerCrossfade = me->modifiers() & Qt::AltModifier;
			const Clip* locked = arrangement::lockedUnder(m_clip, m_clip->startPosition().getTicks(),
				m_clip->endPosition().getTicks(), containerCrossfade ? arrangement::Overlap::Crossfade : arrangement::modes().overlap);
			QString skipped;
			if (!arrangement::afterUserMove(m_clip, m_initialClipPos.getTicks(), &skipped, containerCrossfade)
				&& locked != nullptr) { cliplocks::refuseDropOnto(locked); }
			announceSkippedOverlap(skipped);
		}
	}
	else if (m_action == Action::MoveSelection && mouseMovedDistance(me, 2))
	{
		cliplocks::announceKept(lockedAmong(m_trackView->trackContainerView()->selectedObjects()));
	}
	else if( m_action == Action::Split )
	{
		const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
		const TimePos relPos = position(me).x() * TimePos::ticksPerBar() / ppb;
		if (me->modifiers() & Qt::ShiftModifier)
		{
			destructiveSplitClip(unquantizedModHeld(me) ? relPos : quantizeSplitPos(relPos));
		}
		else
		{
			splitClip(unquantizedModHeld(me) ? relPos : quantizeSplitPos(relPos));
		}
		setMarkerEnabled(false);
	}

	m_action = Action::None;
	delete m_hint;
	m_hint = nullptr;
	s_textFloat->hide();
	updateCursor(me);
	selectableObject::mouseReleaseEvent( me );
}




/*! \brief Set up the context menu for this ClipView.
 *
 *  Set up the various context menu events that can apply to a
 *  ClipView.
 *
 * \param cme The QContextMenuEvent to add the actions to.
 */
void ClipView::contextMenuEvent( QContextMenuEvent * cme )
{
	QVector<ClipView*> selectedClips = getClickedClips();

	// Depending on whether we right-clicked a selection or an individual Clip we will have
	// different labels for the actions.
	bool individualClip = selectedClips.size() <= 1;

	if( cme->modifiers() )
	{
		return;
	}

	// new-p9-9: the menu must not be a child of this view. exec() runs a nested
	// loop; deleting the view (a project load) would destroy a parented stack
	// menu underneath exec(). An unparented stack menu dies exactly once at
	// scope exit, and the view's destroyed() closes it to end the loop.
	QMenu contextMenu;
	const QPointer<ClipView> guard( this );
	connect( this, &QObject::destroyed, &contextMenu, &QMenu::close );

	if( fixedClips() == false && !EditLocks::instance().locks(m_clip) )
	{
		auto removeAction = contextMenu.addAction(
			embed::getIconPixmap( "cancel" ),
			individualClip
				? tr("Delete (middle mousebutton)")
				: tr("Delete selection (middle mousebutton)") );
		connect( removeAction, &QAction::triggered, this,
			[this](){ contextMenuAction( ContextMenuAction::Remove ); } );

		contextMenu.addSeparator();

		auto cutAction = contextMenu.addAction(
			embed::getIconPixmap( "edit_cut" ),
			individualClip
				? tr("Cut")
				: tr("Cut selection") );
		connect( cutAction, &QAction::triggered, this,
			[this](){ contextMenuAction( ContextMenuAction::Cut ); } );
	}

	auto copyAction = contextMenu.addAction(
		embed::getIconPixmap( "edit_copy" ),
		individualClip
			? tr("Copy")
			: tr("Copy selection") );
	connect( copyAction, &QAction::triggered, this,
		[this](){ contextMenuAction( ContextMenuAction::Copy ); } );

	auto pasteAction = contextMenu.addAction(
		embed::getIconPixmap("edit_paste"),
		tr("Paste") );
	connect( pasteAction, &QAction::triggered, this,
		[this](){ contextMenuAction(ContextMenuAction::Paste); } );

	pasteAction->setEnabled(
		Clipboard::hasFormat(Clipboard::MimeType::StringPair) && getTrackView()->getTrackContentWidget()
			->canPasteSelection(m_clip->startPosition(), Clipboard::getMimeData())
		&& !EditLocks::instance().locks(m_clip)  // 0.5.0 theme 2: a paste replaces the clip it lands on
	);

	contextMenu.addSeparator();

	auto muteAction = contextMenu.addAction(
		embed::getIconPixmap( "muted" ),
		(individualClip
			? tr("Mute/unmute (<%1> + middle click)")
			: tr("Mute/unmute selection (<%1> + middle click)")).arg(UI_CTRL_KEY) );
	connect( muteAction, &QAction::triggered, this,
		[this](){ contextMenuAction( ContextMenuAction::Mute ); } );

	contextMenu.addSeparator();

	// Heap submenu owned by the (stack) menu: deleted exactly once with it.
	auto* colorMenu = contextMenu.addMenu(embed::getIconPixmap("colorize"), tr("Clip color"));
	colorMenu->addAction(tr("Change"), this, SLOT(selectColor()));
	colorMenu->addAction(tr("Reset"), this, SLOT(resetColor()));
	colorMenu->addAction(tr("Pick random"), this, SLOT(randomizeColor()));

	contextMenu.addAction(
		m_clip->getAutoResize() ? embed::getIconPixmap("auto_resize_disable") : embed::getIconPixmap("auto_resize"),
		m_clip->getAutoResize() ? tr("Disable auto-resize") : tr("Enable auto-resize"),
		this, &ClipView::toggleSelectedAutoResize
	);

	constructContextMenu( &contextMenu );

	contextMenu.exec( QCursor::pos() );

	// The view may have been deleted while exec() ran (destroyed() closed the
	// menu); touching a member would be use-after-free, so just return.
	if( !guard )
	{
		return;
	}
}

// This method processes the actions from the context menu of the Clip View.
void ClipView::contextMenuAction( ContextMenuAction action )
{
	QVector<ClipView *> active = getClickedClips();
	// active will be later used for the remove, copy, cut or toggleMute methods

	switch( action )
	{
		case ContextMenuAction::Remove:
			remove( active );
			break;
		case ContextMenuAction::Cut:
			cut( active );
			break;
		case ContextMenuAction::Copy:
			copy( active );
			break;
		case ContextMenuAction::Paste:
			paste();
			break;
		case ContextMenuAction::Mute:
			toggleMute( active );
			break;
	}
}

QVector<ClipView *> ClipView::getClickedClips()
{
	// Get a list of selected selectableObjects
	QVector<selectableObject *> sos = getGUI()->songEditor()->m_editor->selectedObjects();

	// Convert to a list of selected ClipVs
	QVector<ClipView *> selection;
	selection.reserve( sos.size() );
	for( auto so: sos )
	{
		auto clipv = dynamic_cast<ClipView*>(so);
		if( clipv != nullptr )
		{
			selection.append( clipv );
		}
	}

	// If we clicked part of the selection, affect all selected clips. Otherwise affect the clip we clicked
	return selection.contains(this)
		? selection
		: QVector<ClipView *>( 1, this );
}

void ClipView::remove( QVector<ClipView *> clipvs )
{
	int kept = 0;
	ProjectJournal* journal = Engine::projectJournal();
	const quint64 undoSerial = journal != nullptr ? journal->topStepSerial() : 0;
	for( auto clipv: clipvs )
	{
		// No need to check if it's nullptr because we check when building the QVector
		// 0.5.0 L12 (WF-044): a locked clip in the selection stays when an unlocked one is deleted (or cut).
		if (EditLocks::instance().locks(clipv->getClip())) { ++kept; continue; }
		clipv->remove();
	}
	if (journal != nullptr) { journal->mergeCheckpointsSince(undoSerial); }
	cliplocks::announceKept(kept);  // 0.5.0 theme 2: and the user is told so
}

void ClipView::copy( QVector<ClipView *> clipvs )
{
	// For copyStringPair()
	using namespace Clipboard;

	// Write the Clips to a DataFile for copying
	DataFile dataFile = createClipDataFiles( clipvs );

	// Copy the Clip type as a key and the Clip data file to the clipboard
	copyStringPair( QString( "clip_%1" ).arg( static_cast<int>(m_clip->getTrack()->type()) ),
		dataFile.toString() );
}

void ClipView::cut( QVector<ClipView *> clipvs )
{
	// Copy the selected Clips
	copy( clipvs );

	// Now that the Clips are copied we can delete them, since we are cutting
	remove( clipvs );
}

void ClipView::paste()
{
	// For getMimeData()
	using namespace Clipboard;

	// 0.5.0 theme 2: a paste replaces the clip it lands on, so not a locked one.
	if (EditLocks::instance().locks(m_clip)) { cliplocks::refuse(m_clip, tr("replaced by a paste"), 3000); return; }
	// If possible, paste the selection on the TimePos of the selected Track and remove it
	TimePos clipPos{m_clip->startPosition()};

	TrackContentWidget *tcw = getTrackView()->getTrackContentWidget();

	if( tcw->pasteSelection( clipPos, getMimeData() ) )
	{
		// If we succeed on the paste we delete the Clip we pasted on
		remove();
	}
}

void ClipView::toggleMute( QVector<ClipView *> clipvs )
{
	// 0.5.0 theme 2 (Luna cluster 5578): the Ctrl+middle-click gesture already refuses a locked
	// clip at the press, so this menu path refuses it too - the edit must not depend on how it was
	// asked for.
	int kept = 0;
	for( auto clipv: clipvs )
	{
		// No need to check for nullptr because we check while building the clipvs QVector
		if (EditLocks::instance().locks(clipv->getClip())) { ++kept; continue; }
		// 0.5.0 Q050-040 (L07): the mute is the registered clip.set_mute command - the same
		// implementation agents use, so the GUI toggle and the agent's unmute chase share one
		// code path and one undo class. An idempotent request (the value is already set) is
		// fine: the model checkpoint only moves when the value does.
		Clip* clip = clipv->getClip();
		ControlRegistry::instance()->invoke(QStringLiteral("clip.set_mute"), QJsonObject{
			{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("muted"), !clip->isMuted()}});
	}
	cliplocks::announceKept(kept);
}

void ClipView::toggleSelectedAutoResize()
{
	const bool newState = !m_clip->getAutoResize();
	std::set<Track*> journaledTracks;
	// 0.5.0 theme 2 (Luna cluster 5578): auto-resize edits the clip, so a locked one keeps its state.
	int kept = 0;
	for (auto clipv: getClickedClips())
	{
		Clip* clip = clipv->getClip();
		if (EditLocks::instance().locks(clip)) { ++kept; continue; }
		if (journaledTracks.insert(clip->getTrack()).second) { clip->getTrack()->addJournalCheckPoint(); }
		clip->setAutoResize(newState);
		clip->updateLength();
	}
	cliplocks::announceKept(kept);
}

/*! \brief How many pixels a bar takes for this ClipView.
 *
 * \return the number of pixels per bar.
 */
float ClipView::pixelsPerBar() const
{
	return m_trackView->trackContainerView()->pixelsPerBar();
}


/*! \brief Save the offsets between all selected tracks and a clicked track */
void ClipView::setInitialOffsets()
{
	QVector<selectableObject *> so = m_trackView->trackContainerView()->selectedObjects();
	QHash<Clip *, TimePos> offsets;
	for (const auto& selectedClip : so)
	{
		auto clipv = dynamic_cast<ClipView*>(selectedClip);
		if( clipv == nullptr )
		{
			continue;
		}
		offsets.insert( clipv->m_clip, clipv->m_clip->startPosition() - m_initialClipPos );
	}

	m_initialOffsets = offsets;
}




/*! \brief Detect whether the mouse moved more than n pixels on screen.
 *
 * \param _me The QMouseEvent.
 * \param distance The threshold distance that the mouse has moved to return true.
 */
bool ClipView::mouseMovedDistance( QMouseEvent * me, int distance )
{
	QPoint dPos = mapToGlobal(position(me)) - m_initialMouseGlobalPos;
	const int pixelsMoved = dPos.manhattanLength();
	return ( pixelsMoved > distance || pixelsMoved < -distance );
}




bool ClipView::unquantizedModHeld( QMouseEvent * me )
{
	return me->modifiers() & Qt::ControlModifier || me->modifiers() & Qt::AltModifier;
}




/*! \brief Calculate the new position of a dragged Clip from a mouse event
 *
 *
 * \param me The QMouseEvent
 */
TimePos ClipView::draggedClipPos(QMouseEvent* me, arrangement::SnapHit* snap)
{
	//Pixels per bar
	const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
	// The pixel distance that the mouse has moved
	const int mouseOff = mapToGlobal(position(me)).x() - m_initialMouseGlobalPos.x();
	TimePos newPos = m_initialClipPos + mouseOff * TimePos::ticksPerBar() / ppb;
	TimePos offset = newPos - m_initialClipPos;
	// If the user is holding alt, or pressed ctrl after beginning the drag, don't quantize
	if ( me->button() != Qt::NoButton || unquantizedModHeld(me) )
	{	// We want to preserve this adjusted offset,  even if the user switches to snapping
		setInitialPos( m_initialMousePos );
	}
	else if ( me->modifiers() & Qt::ShiftModifier )
	{	// If shift is held, quantize position (Default in 1.2.0 and earlier)
		// or end position, whichever is closest to the actual position
		TimePos startQ = newPos.quantize( getGUI()->songEditor()->m_editor->getSnapSize() );
		// Find start position that gives snapped clip end position
		TimePos endQ = ( newPos + m_clip->length() );
		endQ = endQ.quantize( getGUI()->songEditor()->m_editor->getSnapSize() );
		endQ = endQ - m_clip->length();

		// Select the position closest to actual position
		if (std::abs(newPos - startQ) < std::abs(newPos - endQ)) { newPos = startQ; }
		else newPos = endQ;
	}
	else
	{	// Otherwise, quantize moved distance (preserves user offsets)
		newPos = m_initialClipPos + offset.quantize( getGUI()->songEditor()->m_editor->getSnapSize() );
	}
	// 0.5.0 ED-022: a clip with a snap point inside it lands that point on the grid instead of its start.
	const int snapPoint = m_clip->clipEdits().snapTicks;
	if (snapPoint > 0 && me->button() == Qt::NoButton && !unquantizedModHeld(me))
	{
		newPos = TimePos(m_initialClipPos.getTicks() + offset.getTicks() + snapPoint)
			.quantize(getGUI()->songEditor()->m_editor->getSnapSize()) - TimePos(snapPoint);
	}
	// 0.5.0 theme 2: what it snapped to, for the drag preview's snap line - the grid, unless an edge wins below.
	const bool onGrid = me->button() == Qt::NoButton && !unquantizedModHeld(me);
	arrangement::SnapHit hit{newPos.getTicks(), gridLineOf(newPos.getTicks(), m_clip, getGUI()->songEditor()->m_editor->getSnapSize()),
		onGrid ? arrangement::SnapHit::Kind::Grid : arrangement::SnapHit::Kind::None, QString()};
	// 0.5.0 ED-020: other clips' edges and markers are snap targets too, unless snapping is held off.
	if (!unquantizedModHeld(me) && arrangement::modes().snapToEdges)
	{
		const arrangement::SnapHit edge = arrangement::snapToEdgesHit(newPos.getTicks(), m_clip->length().getTicks(), m_clip,
			static_cast<tick_t>(arrangement::SnapEdgePixels * TimePos::ticksPerBar() / ppb));
		if (edge.kind != arrangement::SnapHit::Kind::None) { hit = edge; }
		newPos = edge.start;
	}
	if (snap != nullptr) { *snap = hit; }
	return newPos;
}




void ClipView::pressLocked(QMouseEvent* me)
{
	setInitialPos(position(me));
	m_action = Action::None;
	if (me->modifiers() & KBD_COPY_MODIFIER) { setSelected(!isSelected()); }
	else if (!isSelected())
	{
		if (!(me->modifiers() & Qt::ShiftModifier)) { getGUI()->songEditor()->m_editor->selectAllClips(false); }
		setSelected(true);
	}
	if (m_trackView->trackContainerView()->knifeMode())
	{
		delete m_hint;
		m_hint = cliplocks::refuse(m_clip, tr("split"));
	}
}




bool ClipView::refuseLockedDrag(QMouseEvent* me)
{
	if (m_action != Action::None || !(me->buttons() & Qt::LeftButton) || !EditLocks::instance().locks(m_clip)) { return false; }
	if (m_hint == nullptr && mouseMovedDistance(me, 2)) { m_hint = cliplocks::refuse(m_clip, tr("moved or resized")); }
	setCursor(Qt::ForbiddenCursor);
	return true;
}


int ClipView::knifeMarkerPos( QMouseEvent * me )
{
	//Position relative to start of clip
	const int markerPos = position(me).x();

	//In unquantized mode, we don't have to mess with the position at all
	if ( unquantizedModHeld(me) ) { return markerPos; }
	else
	{	//Otherwise we...
		//1: Convert the position to a TimePos
		const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
		TimePos midiPos = markerPos * TimePos::ticksPerBar() / ppb;
		//2: Snap to the correct position, based on modifier keys
		midiPos = quantizeSplitPos(midiPos);
		//3: Convert back to a pixel position
		return midiPos * ppb / TimePos::ticksPerBar();
	}
}




TimePos ClipView::quantizeSplitPos(TimePos midiPos)
{
	const float snapSize = getGUI()->songEditor()->m_editor->getSnapSize();
	// quantize the length of the new left clip...
	const TimePos leftPos = midiPos.quantize(snapSize);
	//...or right clip...
	const TimePos rightOff = m_clip->length() - midiPos;
	const TimePos rightPos = m_clip->length() - rightOff.quantize(snapSize);
	//...or the global gridlines
	const TimePos globalPos = TimePos(midiPos + m_initialClipPos).quantize(snapSize) - m_initialClipPos;
	//...whichever gives a position closer to the cursor
	if (abs(leftPos - midiPos) <= abs(rightPos - midiPos) && abs(leftPos - midiPos) <= abs(globalPos - midiPos)) { return leftPos; }
	else if (abs(rightPos - midiPos) <= abs(leftPos - midiPos) && abs(rightPos - midiPos) <= abs(globalPos - midiPos)) { return rightPos; }
	else { return globalPos; }
}




// Return the color that the Clip's background should be
QColor ClipView::getColorForDisplay( QColor defaultColor )
{
	// Get the pure Clip color
	auto clipColor = m_clip->color().value_or(m_clip->getTrack()->color().value_or(defaultColor));

	// Set variables
	QColor c, mutedCustomColor;
	bool muted = m_clip->getTrack()->isMuted() || m_clip->isMuted();
	mutedCustomColor = clipColor;
	mutedCustomColor.setHsv( mutedCustomColor.hsvHue(), mutedCustomColor.hsvSaturation() / 4, mutedCustomColor.value() );

	// Change the pure color by state: selected, muted, colored, normal
	if( isSelected() )
	{
		c = hasCustomColor()
			? ( muted
				? mutedCustomColor.darker( 350 )
				: clipColor.darker( 150 ) )
			// gui-1129: a selected clip with no colour of its own was painted selectedColor() whether
			// or not it was muted, so muting the clip a right-click selects changed nothing on screen.
			: ( muted
				? mutedTone( selectedColor(), 350 )
				: selectedColor() );
	}
	else
	{
		if( muted )
		{
			c = hasCustomColor()
				? mutedCustomColor.darker( 250 )
				: mutedBackgroundColor();
		}
		else
		{
			c = clipColor;
		}
	}

	// Return color to caller
	return c;
}

auto ClipView::hasCustomColor() const -> bool
{
	return m_clip->color().has_value() || m_clip->getTrack()->color().has_value();
}

bool ClipView::splitClip(const TimePos pos)
{
	const TimePos splitPos = m_initialClipPos + pos;

	// Don't split if we slid off the Clip or if we're on the clip's start/end
	// Cutting at exactly the start/end position would create a zero length
	// clip (bad), and a clip the same length as the original one (pointless).
	if (splitPos <= m_initialClipPos || splitPos >= m_initialClipEnd) { return false; }
	// 0.5.0 ED-021: with zero-crossing snap on, a sample clip is cut frame-exact at the nearest zero crossing.
	if (arrangement::splitAtZeroCrossing(m_clip, splitPos.getTicks())) { return true; }

	m_clip->getTrack()->addJournalCheckPoint();
	m_clip->getTrack()->saveJournallingState(false);

	auto rightClip = m_clip->clone();

	m_clip->changeLength(splitPos - m_initialClipPos);
	m_clip->setAutoResize(false);

	rightClip->movePosition(splitPos);
	rightClip->changeLength(m_initialClipEnd - splitPos);
	rightClip->setStartTimeOffset(m_clip->startTimeOffset() - m_clip->length());
	rightClip->setAutoResize(false);

	m_clip->getTrack()->restoreJournallingState();
	return true;
}

} // namespace lmms::gui
