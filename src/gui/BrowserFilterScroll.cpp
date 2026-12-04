/*
 * BrowserFilterScroll.cpp - the Browser Search view's filter rows, scrolling when the pane is short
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
#include "BrowserFilterScroll.h"

#include <algorithm>

#include <QFrame>
#include <QResizeEvent>
#include <QVBoxLayout>

namespace lmms::gui
{

BrowserFilterScroll::BrowserFilterScroll(QWidget* parent) :
	QScrollArea(parent)
{
	auto* host = new QWidget;
	m_rows = new QVBoxLayout(host);
	m_rows->setContentsMargins(0, 0, 0, 0);
	m_rows->setSpacing(5);  // the view's own spacing between its rows
	setWidget(host);
	setWidgetResizable(true);  // the host takes the viewport's width and, wrapped, its rows' height
	setFrameShape(QFrame::NoFrame);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
}

QSize BrowserFilterScroll::sizeHint() const
{
	// QScrollArea would cap this at a few lines of text: ask for what the rows wrap to at this width.
	const QWidget* host = widget();
	const QSize hint = host->sizeHint();
	const int width = viewport()->width() > 0 ? viewport()->width() : hint.width();
	const int wrapped = std::max(host->heightForWidth(width), hint.height());
	const int frame = 2 * frameWidth();
	return {hint.width() + frame, wrapped + frame};
}

QSize BrowserFilterScroll::minimumSizeHint() const
{
	const int frame = 2 * frameWidth();
	const QSize least = widget()->minimumSizeHint();  // one row's height each: the rest scrolls
	return {least.width() + frame, least.height() + frame};
}

void BrowserFilterScroll::resizeEvent(QResizeEvent* event)
{
	QScrollArea::resizeEvent(event);
	if (event->size().width() != event->oldSize().width()) { updateGeometry(); }  // the rows wrap differently
}

} // namespace lmms::gui
