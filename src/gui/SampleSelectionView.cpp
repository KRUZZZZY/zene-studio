/*
 * SampleSelectionView.cpp - the sample editor's waveform: a selection with handles, zoomed and scrolled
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
 *
 */

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include "AccessibleCanvas.h"
#include "DesignTokens.h"
#include "SampleClip.h"
#include "SampleEditorDialog.h"

namespace lmms::gui
{

namespace
{

//! The furthest a painted edge may sit from the widget before it is treated as off screen: an off-canvas
//! coordinate is legal in a QRect, an int overflow is not.
constexpr double kOffCanvas = 1.0e9;

//! @a frame rounded to a pixel, kept off an int overflow. A source of 2^31 frames maps to whole pixels too.
int pixelOf(double frame)
{
	return static_cast<int>(std::llround(std::clamp(frame, -kOffCanvas, kOffCanvas)));
}

//! @a frames rounded into [0, @a limit]; a double at the limit's edge never overflows the cast.
FrameCount framesOf(double frames, FrameCount limit)
{
	return frames >= static_cast<double>(limit) ? limit : static_cast<FrameCount>(std::max<long long>(0, std::llround(frames)));
}

} // namespace

SampleSelectionView::SampleSelectionView(QWidget* parent) :
	QWidget(parent)
{
	setMinimumHeight(120);
	setMouseTracking(true);  // the cursor says when it is over an edge's handle
	setFocusPolicy(Qt::StrongFocus);
	setAccessibleName(tr("Waveform"));
	setToolTip(tr("Drag across the waveform to select a range, or drag an edge's handle to move that edge; Ctrl+wheel "
		"zooms around the pointer and the wheel scrolls. From the keyboard: Left/Right move the cursor, Shift+Left/Right "
		"extend the selection, Home/End go to the ends, Ctrl+Plus/Minus zoom, Ctrl+0 shows all and Ctrl+A selects all. "
		"Each button below edits the clip's audio over the range, one undo step per edit."));
	a11y::describeCanvas(this, QAccessible::Canvas, [this] { return readout(); });
	a11y::CanvasKeyCursor::of(this)->setMark([this] {
		return QRect(xOf(to()) - 2, 1, 5, height() - 2);
	});
}

void SampleSelectionView::setClip(SampleClip* clip, FrameCount frames)
{
	if (frames < 0)
	{
		// A SampleBuffer cannot hold INT64_MAX frames: 2^63 frames would be 73 exabytes, so this conversion is
		// exact for every source that can exist.
		frames = clip != nullptr ? static_cast<FrameCount>(clip->sample().sampleSize()) : 0;
	}
	// The same clip at the same length (after a gain, silence, reverse or fade) keeps its selection and its
	// zoom, so the next action applies to it too; a new clip or length starts afresh (review L17 #5).
	if (clip != m_clip || frames != m_frames)
	{
		m_anchor = m_end = 0;
		m_viewFrom = m_viewSpan = 0;
	}
	m_clip = clip;
	m_frames = frames;
	m_thumbnail = clip != nullptr ? SampleThumbnail(clip->sample()) : SampleThumbnail();
	update();
	emit selectionChanged();
}

void SampleSelectionView::setRange(FrameCount from, FrameCount to)
{
	const FrameCount a = std::clamp(std::min(from, to), FrameCount{0}, m_frames);
	const FrameCount b = std::clamp(std::max(from, to), FrameCount{0}, m_frames);
	if (a == this->from() && b == this->to()) { return; }
	m_anchor = a;
	m_end = b;
	update();
	emit selectionChanged();
}

FrameCount SampleSelectionView::viewFrames() const
{
	return m_viewSpan > 0 ? m_viewSpan : m_frames;
}

FrameCount SampleSelectionView::frameAt(int x) const
{
	const double perPixel = static_cast<double>(viewFrames()) / std::max(1, width());
	const double at = static_cast<double>(m_viewFrom) + x * perPixel;
	if (at <= 0.0) { return 0; }
	if (at >= static_cast<double>(m_frames)) { return m_frames; }
	return static_cast<FrameCount>(at);
}

int SampleSelectionView::xOf(FrameCount frame) const
{
	const double pixels = static_cast<double>(frame - m_viewFrom) * std::max(1, width())
		/ static_cast<double>(std::max<FrameCount>(1, viewFrames()));
	return pixelOf(pixels);
}

SampleSelectionView::Edge SampleSelectionView::edgeAt(int x) const
{
	if (to() <= from()) { return Edge::None; }
	const int toStart = std::abs(x - xOf(from()));
	const int toEnd = std::abs(x - xOf(to()));
	if (std::min(toStart, toEnd) > tokens::targetSize() / 2) { return Edge::None; }
	return toEnd <= toStart ? Edge::End : Edge::Start;
}

void SampleSelectionView::setView(FrameCount first, FrameCount span)
{
	const FrameCount least = std::min(m_frames, static_cast<FrameCount>(std::max(1, width())));  // a frame a pixel at the most
	span = std::clamp(span, least, std::max(least, m_frames));
	m_viewSpan = span >= m_frames ? 0 : span;
	m_viewFrom = std::clamp(first, FrameCount{0}, std::max<FrameCount>(0, m_frames - viewFrames()));
	update();
}

void SampleSelectionView::zoomBy(double factor, int anchorX)
{
	if (m_frames <= 0 || factor <= 0.0) { return; }
	const FrameCount anchor = frameAt(anchorX);
	const FrameCount span = sampleeditor::detail::zoomedSpan(viewFrames(), factor, m_frames);
	setView(anchor - framesOf(static_cast<double>(anchorX) / std::max(1, width()) * static_cast<double>(span), span), span);
}

void SampleSelectionView::zoomToSelection()
{
	if (to() <= from()) { return; }
	// A little room either side, so both handles show.
	setView(static_cast<qint64>(from()) - sampleeditor::detail::selectionPad(from(), to()),
		sampleeditor::detail::selectionViewSpan(from(), to()));
}

void SampleSelectionView::showAll()
{
	setView(0, m_frames);
}

void SampleSelectionView::paintEvent(QPaintEvent*)
{
	const tokens::Palette& pal = tokens::palette();
	QPainter p(this);
	p.fillRect(rect(), pal.control);
	if (m_frames <= 0) { return; }
	const int left = xOf(from());
	QColor selection = pal.accent;
	selection.setAlpha(70);
	p.fillRect(QRect(left, 0, std::max(1, xOf(to()) - left), height()), selection);
	p.setPen(pal.text);
	const double scale = static_cast<double>(width()) / static_cast<double>(std::max<FrameCount>(1, viewFrames()));
	const double wholeX = -static_cast<double>(m_viewFrom) * scale;
	const double wholeW = static_cast<double>(m_frames) * scale;
	if (wholeX < -kOffCanvas || wholeX + wholeW > kOffCanvas)
	{
		// cluster new-p8-214-port (round 5): the whole-source pixel rectangle cannot be held in an
		// int, and clamping its origin and width independently puts the visible window entirely
		// off screen - the waveform would disappear at close zoom near a wide source's end.
		// Pass the visible window itself (rect() at viewFrom..viewFrom+viewFrames()) and carry
		// the true frame offset at wide precision; the kept call below is for every window whose
		// whole rectangle fits, which is every ordinary source. kOffCanvas is not raised: a
		// qint64 source still exceeds it, and the mapping would still break.
		SampleThumbnail::VisualizeParameters param;
		param.sampleRect = rect();
		param.viewportRect = rect();
		param.sampleStart = static_cast<float>(static_cast<double>(m_viewFrom) / static_cast<double>(std::max<FrameCount>(1, m_frames)));
		param.sampleEnd = static_cast<float>(static_cast<double>(m_viewFrom + viewFrames()) / static_cast<double>(std::max<FrameCount>(1, m_frames)));
		const qint64 bufferFrames = m_clip.isNull() ? 0 : static_cast<qint64>(m_clip->sample().sampleSize());
		const double ratio = bufferFrames > 0 && m_frames > 0
			? static_cast<double>(bufferFrames) / static_cast<double>(m_frames) : 1.0;
		param.frameSpan = std::max<qint64>(std::max(1, width()),
			static_cast<qint64>(std::llround(static_cast<double>(viewFrames()) * ratio)));
		// At least a buffer frame per pixel column (above): a close zoom over a stated-longer
		// source would otherwise round the window's buffer span below the width and draw one
		// flat frame. The offset clamps inside the buffer for the same reason: a window at the
		// stated source's end rounds to the buffer's end, past its last frame.
		const qint64 latestOffset = std::max<qint64>(0, bufferFrames - param.frameSpan);
		param.frameOffset = std::clamp<qint64>(
			static_cast<qint64>(std::llround(static_cast<double>(m_viewFrom) * ratio)), 0, latestOffset);
		m_thumbnail.visualize(param, p);
	}
	else
	{
		const QRect whole(pixelOf(wholeX), 0, pixelOf(wholeW), height());
		m_thumbnail.visualize({.sampleRect = whole, .viewportRect = rect()}, p);
	}
	if (to() > from())
	{
		paintHandle(p, from(), Edge::Start);
		paintHandle(p, to(), Edge::End);
	}
	else { p.fillRect(QRect(left, 0, 1, height()), pal.text); }  // a click without a drag: where it was
}

void SampleSelectionView::paintHandle(QPainter& p, FrameCount frame, Edge edge) const
{
	const tokens::Palette& pal = tokens::palette();
	const int x = xOf(frame);
	p.fillRect(QRect(x - 1, 0, 2, height()), pal.accent);
	// A flag at the top and the bottom pointing into the range - "[" at the start, "]" at the end - so the two
	// edges differ in shape, not only in place.
	const int w = tokens::space::md;
	const int h = tokens::space::lg;
	const int flagX = edge == Edge::Start ? x : x - w;
	for (const int y : {0, height() - h})
	{
		const QRect flag(flagX, y, w, h);
		p.fillRect(flag, pal.accent);
		tokens::strokeCrisp(p, QRectF(flag), pal.text);
	}
}

FrameCount SampleSelectionView::keyboardStep() const
{
	return std::max<FrameCount>(1, viewFrames() / 100);
}

QString SampleSelectionView::readout() const
{
	if (m_frames <= 0) { return tr("No audio"); }
	return tr("Frames %1 to %2 of %3; showing %4 frames from %5")
		.arg(from()).arg(to()).arg(m_frames).arg(viewFrames()).arg(m_viewFrom);
}

namespace
{

bool zoomKey(SampleSelectionView* view, int key, bool ctrl)
{
	if (!ctrl) { return false; }
	switch (key)
	{
		case Qt::Key_Plus:
		case Qt::Key_Equal: view->zoomBy(2.0, view->width() / 2); return true;
		case Qt::Key_Minus: view->zoomBy(0.5, view->width() / 2); return true;
		case Qt::Key_0: view->showAll(); return true;
		default: return false;
	}
}

bool cursorKey(int key, FrameCount current, FrameCount step, FrameCount frames, FrameCount* target)
{
	switch (key)
	{
		case Qt::Key_Left: *target = std::clamp(current - step, FrameCount{0}, frames); return true;
		case Qt::Key_Right: *target = std::clamp(current + step, FrameCount{0}, frames); return true;
		case Qt::Key_Home: *target = 0; return true;
		case Qt::Key_End: *target = frames; return true;
		default: return false;
	}
}

} // namespace

void SampleSelectionView::keyPressEvent(QKeyEvent* event)
{
	if (m_frames <= 0) { QWidget::keyPressEvent(event); return; }
	const bool ctrl = event->modifiers().testFlag(Qt::ControlModifier);
	if (ctrl && event->key() == Qt::Key_A)
	{
		m_anchor = 0;
		m_end = m_frames;
		update();
		emit selectionChanged();
		return;
	}
	if (zoomKey(this, event->key(), ctrl))
	{
		update();
		emit selectionChanged();
		return;
	}
	FrameCount target = 0;
	if (cursorKey(event->key(), to(), keyboardStep(), m_frames, &target))
	{
		if (event->modifiers().testFlag(Qt::ShiftModifier)) { m_end = target; }
		else { m_anchor = m_end = target; }
		update();
		emit selectionChanged();
		return;
	}
	QWidget::keyPressEvent(event);
}

void SampleSelectionView::mousePressEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton) { return; }  // as the drag: only the left button selects
	switch (edgeAt(event->pos().x()))
	{
	case Edge::Start: m_anchor = to(); m_end = from(); break;  // the other edge stays where it is
	case Edge::End: m_anchor = from(); m_end = to(); break;
	case Edge::None: m_anchor = m_end = frameAt(event->pos().x()); break;
	}
	update();
	emit selectionChanged();
}

void SampleSelectionView::mouseMoveEvent(QMouseEvent* event)
{
	if (!(event->buttons() & Qt::LeftButton))
	{
		setCursor(edgeAt(event->pos().x()) != Edge::None ? Qt::SizeHorCursor : Qt::IBeamCursor);
		return;
	}
	m_end = frameAt(event->pos().x());
	update();
	emit selectionChanged();
}

void SampleSelectionView::wheelEvent(QWheelEvent* event)
{
	const int delta = event->angleDelta().y() != 0 ? event->angleDelta().y() : event->angleDelta().x();
	if (delta == 0 || m_frames <= 0) { return; }
	if (event->modifiers().testFlag(Qt::ControlModifier)) { zoomBy(delta > 0 ? 1.25 : 0.8, static_cast<int>(event->position().x())); }
	else { setView(m_viewFrom - static_cast<FrameCount>(delta) * viewFrames() / 1200, viewFrames()); }  // a notch: a tenth
	event->accept();
}

} // namespace lmms::gui
