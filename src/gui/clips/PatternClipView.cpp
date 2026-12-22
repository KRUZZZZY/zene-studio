/*
 * PatternClipView.cpp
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

#include "PatternClipView.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <QApplication>
#include <QMenu>
#include <QPainter>

#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "RenameDialog.h"
#include "TrackContainerView.h"
#include "TrackView.h"

namespace lmms::gui
{

namespace
{

// The pattern preview multiplies tick counts (int32 each) by bars and by
// pixels per bar, and adds pattern-length steps to the result. Done in int,
// a long pattern overflows (undefined behaviour) and a note in a very long
// pattern lands off-screen. These helpers keep the whole chain in int64,
// clamped far beyond any widget, so sums and visible-repetition products of
// clamped values stay inside int64.
constexpr std::int64_t kMaxPreviewCoord = 4000000000000000000LL;

std::int64_t clampPreviewCoord(std::int64_t value)
{
	return std::clamp(value, -kMaxPreviewCoord, kMaxPreviewCoord);
}

// Divisor is positive at every call site, so the remainder carries the
// dividend's sign and only a negative dividend needs the floor adjustment.
std::int64_t floorDivPreview(std::int64_t dividend, std::int64_t divisor)
{
	std::int64_t quotient = dividend / divisor;
	if (dividend % divisor != 0 && dividend < 0) { --quotient; }
	return quotient;
}

std::int64_t ceilDivPreview(std::int64_t dividend, std::int64_t divisor)
{
	std::int64_t quotient = dividend / divisor;
	if (dividend % divisor != 0 && dividend > 0) { ++quotient; }
	return quotient;
}

std::int64_t previewCoordFromDouble(double value)
{
	if (std::isnan(value)) { return 0; }
	if (value > static_cast<double>(kMaxPreviewCoord)) { return kMaxPreviewCoord; }
	if (value < -static_cast<double>(kMaxPreviewCoord)) { return -kMaxPreviewCoord; }
	return static_cast<std::int64_t>(value);
}

std::int64_t ticksToPreviewPixels(std::int64_t ticks, double pixelsPerBar, std::int64_t ticksPerBar)
{
	if (ticksPerBar <= 0) { return 0; }
	return previewCoordFromDouble(
		static_cast<double>(ticks) * pixelsPerBar / static_cast<double>(ticksPerBar));
}

struct VisibleRepetitions
{
	std::int64_t first;
	std::int64_t last; // inclusive; first > last means nothing is on screen
};

// The repetition indices in [lowest, highest] whose note rectangle
// [baseLeft + i * step, +noteWidth) intersects [0, widgetWidth). Computing
// the range (instead of counting every repetition of a long clip and
// painting off-screen) also bounds the paint loop by the widget width.
VisibleRepetitions visibleRepetitions(std::int64_t baseLeft, std::int64_t step,
	std::int64_t noteWidth, std::int64_t widgetWidth,
	std::int64_t lowest, std::int64_t highest)
{
	if (step <= 0)
	{
		// Every repetition shares one x when the step is zero (or moves it
		// by the step from the base when negative): draw at most that one.
		const std::int64_t degenerateLeft = clampPreviewCoord(baseLeft - step);
		if (degenerateLeft > -noteWidth && degenerateLeft < widgetWidth) { return {-1, -1}; }
		return {1, 0};
	}
	const std::int64_t firstVisible = floorDivPreview(-noteWidth - baseLeft, step) + 1;
	const std::int64_t lastVisible = ceilDivPreview(widgetWidth - baseLeft, step) - 1;
	return {std::max(lowest, firstVisible), std::min(highest, lastVisible)};
}

} // namespace


PatternClipView::PatternClipView(Clip* _clip, TrackView* _tv) :
	ClipView( _clip, _tv ),
	m_patternClip(dynamic_cast<PatternClip*>(_clip)),
	m_paintPixmap()
{
	connect( _clip->getTrack(), SIGNAL(dataChanged()), 
			this, SLOT(update()));
	connect(Engine::patternStore(), &TrackContainer::trackAdded,
			this, &PatternClipView::update);
	connect(Engine::patternStore(), &TrackContainer::trackRemoved,
			this, &PatternClipView::update);
	connect(Engine::patternStore(), &TrackContainer::trackMoved,
			this, &PatternClipView::update);

	setStyle( QApplication::style() );
}

void PatternClipView::constructContextMenu(QMenu* _cm)
{
	auto a = new QAction(embed::getIconPixmap("pattern_track"), tr("Open in Pattern Editor"), _cm);
	_cm->insertAction( _cm->actions()[0], a );
	connect( a, SIGNAL(triggered(bool)),
			this, SLOT(openInPatternEditor()));
	_cm->insertSeparator( _cm->actions()[1] );
	_cm->addSeparator();
	_cm->addAction( embed::getIconPixmap( "reload" ), tr( "Reset name" ),
						this, SLOT(resetName()));
	_cm->addAction( embed::getIconPixmap( "edit_rename" ),
						tr( "Change name" ),
						this, SLOT(changeName()));
}




void PatternClipView::mouseDoubleClickEvent(QMouseEvent*)
{
	if (m_trackView->trackContainerView()->knifeMode()) { return; }

	openInPatternEditor();
}




void PatternClipView::paintEvent(QPaintEvent*)
{
	QPainter painter( this );

	if( !needsUpdate() )
	{
		painter.drawPixmap( 0, 0, m_paintPixmap );
		return;
	}

	setNeedsUpdate( false );

	if (m_paintPixmap.isNull() || m_paintPixmap.size() != size())
	{
		m_paintPixmap = QPixmap(size());
	}

	QPainter p( &m_paintPixmap );

	QLinearGradient lingrad( 0, 0, 0, height() );
	QColor c = getColorForDisplay( painter.background().color() );
	
	lingrad.setColorAt( 0, c.lighter( 130 ) );
	lingrad.setColorAt( 1, c.lighter( 70 ) );

	// paint a black rectangle under the clip to prevent glitches with transparent backgrounds
	p.fillRect( rect(), QColor( 0, 0, 0 ) );

	const double pixelsPerBarValue = static_cast<double>(pixelsPerBar());
	const std::int64_t ticksPerBarValue = static_cast<std::int64_t>(TimePos::ticksPerBar());
	const std::int64_t patternBars = static_cast<std::int64_t>(
		Engine::patternStore()->lengthOfPattern(m_patternClip->patternIndex()));
	const std::int64_t ticksPerPattern = clampPreviewCoord(patternBars * ticksPerBarValue);
	const std::int64_t pixelsPerPattern = previewCoordFromDouble(
		static_cast<double>(patternBars) * pixelsPerBarValue);
	std::int64_t offsetTicks = ticksPerPattern > 0
		? static_cast<std::int64_t>(m_patternClip->startTimeOffset().getTicks()) % ticksPerPattern
		: 0;
	std::int64_t offset = pixelsPerPattern > 0
		? ticksToPreviewPixels(offsetTicks, pixelsPerBarValue, ticksPerBarValue) % pixelsPerPattern
		: 0;
	if (offset < 2) {
		offset += pixelsPerPattern;
		offsetTicks += ticksPerPattern;
	}

	if( gradient() )
	{
		p.fillRect( rect(), lingrad );
	}
	else
	{
		p.fillRect( rect(), c );
	}

	// Draw notes

	const int patternIndex = static_cast<PatternTrack*>(m_patternClip->getTrack())->patternIndex();
	// Count the number of non-empty instrument tracks.
	// Only used midi tracks will be drawn, but empty tracks will still give a bit of empty space for padding.
	int numberInstrumentTracksUsed = 0;
	for (const auto& track : Engine::patternStore()->tracks())
	{
		const MidiClip* const mClip = dynamic_cast<MidiClip*>(track->getClip(patternIndex));
		if (mClip && mClip->notes().size() > 0)
		{
			numberInstrumentTracksUsed++;
		}
	}
	const auto totalTracks = Engine::patternStore()->tracks().size();
	const auto numberEmptyTracks = totalTracks - numberInstrumentTracksUsed;

	const float totalHeight = height() * (1.0f - 2 * m_verticalPadding);
	const float totalHeightForEmptyTracks = totalTracks > 0
		? totalHeight * numberEmptyTracks / totalTracks * m_emptyTrackHeightRatio
		: 0.f;
	const float totalHeightForTracks = totalHeight - totalHeightForEmptyTracks;

	const float trackHeight = numberInstrumentTracksUsed > 0
		? totalHeightForTracks / numberInstrumentTracksUsed
		: 0.f;
	const float emptyTrackHeight = numberEmptyTracks > 0
		? totalHeightForEmptyTracks / numberEmptyTracks
		: 0.f;

	const int verticalNoteSpacing = trackHeight * m_noteVerticalSpacing;
	const int horizontalNoteSpacing = pixelsPerBar() / TimePos::stepsPerBar() * m_noteHorizontalSpacing;

	float lastY = height() * m_verticalPadding;
	for (const auto& track : Engine::patternStore()->tracks())
	{
		const MidiClip* const mClip = dynamic_cast<MidiClip*>(track->getClip(patternIndex));
		if (!mClip || mClip->notes().size() == 0)
		{
			lastY += emptyTrackHeight;
			continue;
		}

		// Compare how long the clip view is compared to the underlying pattern. The
		// repetitions drawn run from -1 (possible previous bar from the start
		// offset) through fullRepetitions (the ceiling repetition). Keep the
		// quotient in int64: adding the old two to an INT_MAX quotient overflowed.
		// A clip of zero length has no period to repeat, so it has no full repetitions (not a division by zero).
		const std::int64_t midiLengthTicks = static_cast<std::int64_t>(mClip->length().getTicks());
		const std::int64_t fullRepetitions = midiLengthTicks > 0
			? static_cast<std::int64_t>(getClip()->length().getTicks()) / midiLengthTicks
			: 0;
		for (const Note* note : mClip->notes())
		{
			const std::int64_t noteLeft = clampPreviewCoord(
				ticksToPreviewPixels(
					clampPreviewCoord(static_cast<std::int64_t>(note->pos().getTicks()) + offsetTicks),
					pixelsPerBarValue, ticksPerBarValue)
				+ horizontalNoteSpacing / 2);
			QRect noteRect = QRect(
				0,
				lastY + verticalNoteSpacing / 2,
				std::max(1.0f, pixelsPerBar() / TimePos::stepsPerBar() - horizontalNoteSpacing),
				std::max(1.0f, trackHeight - verticalNoteSpacing)
			);
			const auto noteColor = QColor(m_noteColor.red(), m_noteColor.green(), m_noteColor.blue(), std::clamp(note->getVolume() * 255 / 100, 50, 255));
			// Only the repetitions that can land on this widget are painted;
			// a clip millions of repetitions long otherwise paints (or, in
			// int, overflows) its way across the whole number line.
			const VisibleRepetitions visible = visibleRepetitions(
				noteLeft, pixelsPerPattern, noteRect.width(), width(), -1, fullRepetitions);
			// visible.first is on screen whenever the range is non-empty, so
			// this product stays within the clamped coordinate range.
			std::int64_t repetitionLeft = clampPreviewCoord(
				noteLeft + visible.first * pixelsPerPattern);
			for (std::int64_t i = visible.first; i <= visible.last; ++i, repetitionLeft += pixelsPerPattern)
			{
				noteRect.moveLeft(static_cast<int>(repetitionLeft));
				p.fillRect(noteRect, noteColor);
			}
		}
		lastY += trackHeight;
	}
	
	// bar lines
	const int lineSize = 3;

	p.setPen( c.darker( 200 ) );

	if (pixelsPerPattern > 0)
	{
		for (std::int64_t x = offset; x < static_cast<std::int64_t>(width()) - 2;)
		{
			p.drawLine( static_cast<int>(x), BORDER_WIDTH, static_cast<int>(x), BORDER_WIDTH + lineSize );
			p.drawLine( static_cast<int>(x), rect().bottom() - ( BORDER_WIDTH + lineSize ),
			 	static_cast<int>(x), rect().bottom() - BORDER_WIDTH );
			// The next line is past the widget (or would overflow the step).
			if (pixelsPerPattern > static_cast<std::int64_t>(width()) - x) { break; }
			x += pixelsPerPattern;
		}
	}

	// clip name
	paintTextLabel(m_patternClip->name(), p);

	// inner border
	p.setPen( c.lighter( 130 ) );
	p.drawRect( 1, 1, rect().right() - BORDER_WIDTH,
		rect().bottom() - BORDER_WIDTH );	

	// outer border
	p.setPen( c.darker( 300 ) );
	p.drawRect( 0, 0, rect().right(), rect().bottom() );
	
	// draw the 'muted' pixmap only if the clip was manually muted
	if (m_patternClip->isMuted())
	{
		const int spacing = BORDER_WIDTH;
		const int size = 14;
		p.drawPixmap( spacing, height() - ( size + spacing ),
			embed::getIconPixmap( "muted", size, size ) );
	}
	
	if (m_marker)
	{
		p.setPen(markerColor());
		p.drawLine(m_markerPos, rect().bottom(), m_markerPos, rect().top());
	}
	
	p.end();
	
	painter.drawPixmap( 0, 0, m_paintPixmap );
}




void PatternClipView::openInPatternEditor()
{
	Engine::patternStore()->setCurrentPattern(m_patternClip->patternIndex());

	getGUI()->mainWindow()->togglePatternEditorWin(true);
}




void PatternClipView::resetName() { m_patternClip->setName(""); }




void PatternClipView::changeName()
{
	QString s = m_patternClip->name();
	RenameDialog rename_dlg( s );
	rename_dlg.exec();
	m_patternClip->setName(s);
}



void PatternClipView::update()
{
	setToolTip(m_patternClip->name());

	ClipView::update();
}

} // namespace lmms::gui
