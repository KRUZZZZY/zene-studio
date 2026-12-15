/*
 * CrosshairGuides.cpp - the cross-hair guide shared by the arranger, the note
 *                       editor and the automation editor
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

#include "CrosshairGuides.h"

#include <QCursor>
#include <QEvent>
#include <QPainter>
#include <QPointer>
#include <QTimer>

#include "DesignTokens.h"

namespace lmms::gui
{

namespace
{

constexpr int PollMs = 33; //!< about 30 times a second, only while shown

QList<QPointer<CrosshairGuides>> s_guides;
bool s_shown = false;

} // namespace

CrosshairGuides::CrosshairGuides(QWidget* canvas, const QString& objectName) :
	QWidget(canvas),
	m_timer(new QTimer(this))
{
	setObjectName(objectName);
	setAttribute(Qt::WA_TransparentForMouseEvents);
	setAttribute(Qt::WA_NoSystemBackground);
	setFocusPolicy(Qt::NoFocus);
	canvas->installEventFilter(this);
	connect(m_timer, &QTimer::timeout, this, [this] { follow(); });
	hide();
}

void CrosshairGuides::setShown(bool shown)
{
	coverCanvas();
	setVisible(shown);
	raise();
	if (shown)
	{
		m_timer->start(PollMs);
		// The pointer is read by the poll once it moves: showing sets the guides
		// at the pointer the canvas is already under (a first follow here would
		// paint a guide where no pointer hovered).
	}
	else
	{
		m_timer->stop();
	}
}

bool CrosshairGuides::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == parentWidget() && event->type() == QEvent::Resize) { coverCanvas(); }
	return false;
}

void CrosshairGuides::paintEvent(QPaintEvent*)
{
	if (!rect().contains(m_at)) { return; }
	QPainter p(this);
	QColor line = tokens::palette().playhead;
	line.setAlpha(110);
	p.setPen(QPen(line, 1, Qt::DashLine));
	p.drawLine(m_at.x(), 0, m_at.x(), height());
	p.drawLine(0, m_at.y(), width(), m_at.y());
}

void CrosshairGuides::follow()
{
	const QPoint at = mapFromGlobal(QCursor::pos());
	const QPoint next = rect().contains(at) ? at : QPoint(-1, -1);
	if (next == m_at) { return; }
	m_at = next;
	update();
}

void CrosshairGuides::coverCanvas()
{
	if (parentWidget() != nullptr) { setGeometry(parentWidget()->rect()); }
}

bool guidesShown()
{
	return s_shown;
}

void installCrosshairGuides(QWidget* canvas, const QString& objectName)
{
	if (canvas == nullptr) { return; }
	for (const QPointer<CrosshairGuides>& installed : s_guides)
	{
		if (!installed.isNull() && installed->parentWidget() == canvas) { return; }
	}
	auto* guides = new CrosshairGuides(canvas, objectName);
	s_guides.append(guides);
	guides->setShown(s_shown);
}

void showCrosshairGuides(bool shown)
{
	s_shown = shown;
	// A canvas destroyed while the guides were on leaves a null entry behind.
	for (int i = s_guides.size() - 1; i >= 0; --i)
	{
		if (s_guides.at(i).isNull()) { s_guides.removeAt(i); }
	}
	for (const QPointer<CrosshairGuides>& guides : s_guides)
	{
		if (!guides.isNull()) { guides->setShown(shown); }
	}
}

} // namespace lmms::gui
