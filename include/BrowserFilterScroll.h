/*
 * BrowserFilterScroll.h - the Browser Search view's filter rows, scrolling when the pane is short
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
#ifndef LMMS_GUI_BROWSER_FILTER_SCROLL_H
#define LMMS_GUI_BROWSER_FILTER_SCROLL_H

#include <QScrollArea>

class QVBoxLayout;

namespace lmms::gui
{

/*! gui-1201: the Search view's filter rows (kind/source/category, tempo/key, the action buttons), which wrap
 *  across several rows in a narrow panel. Left in the view's own column they were squeezed into each other
 *  when the Browser pane was shorter than the wrapped rows need, and the buttons drew over the labels under
 *  them. Here they sit in a scroll area instead: it asks for the height its rows wrap to, gives up part of it
 *  to the results list when the pane is short (the list stays on screen), and scrolls the rows it cannot show,
 *  each at its own whole size. */
class BrowserFilterScroll : public QScrollArea
{
public:
	explicit BrowserFilterScroll(QWidget* parent);

	//! Where the rows go (BrowserSearchRow layouts).
	QVBoxLayout* rows() const { return m_rows; }

	QSize sizeHint() const override;
	QSize minimumSizeHint() const override;

protected:
	void resizeEvent(QResizeEvent* event) override;

private:
	QVBoxLayout* m_rows = nullptr;
};

} // namespace lmms::gui

#endif // LMMS_GUI_BROWSER_FILTER_SCROLL_H
