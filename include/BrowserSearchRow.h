/*
 * BrowserSearchRow.h - a row of the Browser Search view, which wraps when the panel is narrow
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
#ifndef LMMS_GUI_BROWSER_SEARCH_ROW_H
#define LMMS_GUI_BROWSER_SEARCH_ROW_H

#include <QLayout>
#include <QList>

class QWidget;

namespace lmms::gui
{

/*! gui-1129: a row of the search view, which wraps instead of running past the Browser panel's right
 *  edge. The panel is a side column - 280 px at the shell's default, 220 px at its floor - and the
 *  filters, the tempo/key facets and the buttons are each wider than that in one line, so a fixed
 *  horizontal row put everything past the edge where the panel clipped it away. Here a unit (a
 *  caption with the control it names, or one control) moves to the next row as a whole, and each
 *  control keeps its own size: nothing is crushed or cut off. The row reports the height its rows need
 *  through heightForWidth, which the view's QVBoxLayout honours, so a row that wraps simply gets
 *  taller. Wide enough, a row is the one line it was. */
class BrowserSearchRow : public QLayout
{
public:
	BrowserSearchRow();
	~BrowserSearchRow() override;
	BrowserSearchRow(const BrowserSearchRow&) = delete;
	BrowserSearchRow& operator=(const BrowserSearchRow&) = delete;

	//! @a widgets stay together on one row.
	void addUnit(const QList<QWidget*>& widgets);

	void addItem(QLayoutItem* item) override;
	int count() const override { return static_cast<int>(m_items.size()); }
	QLayoutItem* itemAt(int index) const override { return m_items.value(index); }
	QLayoutItem* takeAt(int index) override;
	Qt::Orientations expandingDirections() const override { return {}; }
	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
	QSize sizeHint() const override;
	QSize minimumSize() const override;
	void setGeometry(const QRect& rect) override;

private:
	struct Row { int firstUnit = 0; int width = 0; int height = 0; };
	//! What a control asks for: its hint, but never less than its own minimum.
	static QSize itemSize(const QLayoutItem* item) { return item->sizeHint().expandedTo(item->minimumSize()); }
	int firstItemOf(int unit) const;
	QSize unitSize(int unit) const;
	QList<Row> rows(int width) const;
	int placeUnit(int unit, int x, int y, int rowHeight) const;
	int arrange(const QRect& rect, bool apply) const;

	QList<QLayoutItem*> m_items;
	QList<int> m_units;  //!< how many items each unit holds, in order
};

} // namespace lmms::gui

#endif // LMMS_GUI_BROWSER_SEARCH_ROW_H
