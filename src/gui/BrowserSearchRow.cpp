/*
 * BrowserSearchRow.cpp - a row of the Browser Search view, which wraps when the panel is narrow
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
#include "BrowserSearchRow.h"

#include <algorithm>
#include <limits>

#include <QWidget>

namespace lmms::gui
{

BrowserSearchRow::BrowserSearchRow()
{
	setContentsMargins(0, 0, 0, 0);
}

BrowserSearchRow::~BrowserSearchRow()
{
	while (QLayoutItem* item = takeAt(0)) { delete item; }
}

void BrowserSearchRow::addUnit(const QList<QWidget*>& widgets)
{
	for (QWidget* widget : widgets)
	{
		// Native buttons and combo boxes may fix their vertical size policy; let them fill their
		// row's height instead of pinning a pixel height that breaks at another DPI.
		QSizePolicy policy = widget->sizePolicy();
		policy.setVerticalPolicy(QSizePolicy::Minimum);
		widget->setSizePolicy(policy);
		m_items.append(new QWidgetItem(widget));
	}
	m_units.append(static_cast<int>(widgets.size()));
	invalidate();
}

void BrowserSearchRow::addItem(QLayoutItem* item)
{
	m_items.append(item);
	m_units.append(1);
	invalidate();
}

QLayoutItem* BrowserSearchRow::takeAt(int index)
{
	if (index < 0 || index >= m_items.size()) { return nullptr; }
	int first = 0;
	for (int unit = 0; unit < m_units.size(); first += m_units.at(unit++))
	{
		if (index >= first + m_units.at(unit)) { continue; }
		if (--m_units[unit] == 0) { m_units.removeAt(unit); }
		break;
	}
	invalidate();
	return m_items.takeAt(index);
}

void BrowserSearchRow::setGeometry(const QRect& rect)
{
	QLayout::setGeometry(rect);
	arrange(rect, true);
}

int BrowserSearchRow::firstItemOf(int unit) const
{
	int first = 0;
	for (int i = 0; i < unit && i < m_units.size(); ++i) { first += m_units.at(i); }
	return first;
}

QSize BrowserSearchRow::unitSize(int unit) const
{
	QSize size(0, 0);  // not QSize(), whose -1 width would come off every unit
	for (int i = firstItemOf(unit); i < firstItemOf(unit + 1); ++i)
	{
		if (m_items.at(i)->isEmpty()) { continue; }
		const QSize item = itemSize(m_items.at(i));
		size = QSize(size.width() + (size.width() > 0 ? spacing() : 0) + item.width(),
			std::max(size.height(), item.height()));
	}
	return size;
}

QList<BrowserSearchRow::Row> BrowserSearchRow::rows(int width) const
{
	QList<Row> laid{Row{}};
	for (int unit = 0; unit < m_units.size(); ++unit)
	{
		const QSize size = unitSize(unit);
		if (size.width() <= 0) { continue; }  // every widget in it is hidden
		if (laid.constLast().width > 0 && laid.constLast().width + spacing() + size.width() > width)
		{
			laid.append(Row{unit, 0, 0});
		}
		Row& row = laid.last();
		row.width += (row.width > 0 ? spacing() : 0) + size.width();
		row.height = std::max(row.height, size.height());
	}
	return laid;
}

int BrowserSearchRow::placeUnit(int unit, int x, int y, int rowHeight) const
{
	for (int i = firstItemOf(unit); i < firstItemOf(unit + 1); ++i)
	{
		if (m_items.at(i)->isEmpty()) { continue; }
		const QSize size = itemSize(m_items.at(i));
		// The whole row's height: their top edges stay aligned even when the platform gives
		// labels and buttons slightly different size hints.
		m_items.at(i)->setGeometry(QRect(x, y, size.width(), rowHeight));
		x += size.width() + spacing();
	}
	return x;
}

int BrowserSearchRow::arrange(const QRect& rect, bool apply) const
{
	const QMargins margins = contentsMargins();
	const QRect area = rect.marginsRemoved(margins);
	const QList<Row> laid = rows(area.width());
	int y = area.y();
	for (int r = 0; r < laid.size(); ++r)
	{
		const int end = r + 1 < laid.size() ? laid.at(r + 1).firstUnit : static_cast<int>(m_units.size());
		int x = area.x();
		for (int unit = laid.at(r).firstUnit; apply && unit < end; ++unit) { x = placeUnit(unit, x, y, laid.at(r).height); }
		y += laid.at(r).height + (r + 1 < laid.size() ? spacing() : 0);
	}
	return y - area.y() + margins.top() + margins.bottom();
}

QSize BrowserSearchRow::sizeHint() const
{
	const Row row = rows(std::numeric_limits<int>::max() / 2).constFirst();
	const QMargins m = contentsMargins();
	return {row.width + m.left() + m.right(), row.height + m.top() + m.bottom()};
}

QSize BrowserSearchRow::minimumSize() const
{
	QSize widest(0, 0);
	for (int unit = 0; unit < m_units.size(); ++unit) { widest = widest.expandedTo(unitSize(unit)); }
	const QMargins m = contentsMargins();
	return {widest.width() + m.left() + m.right(), widest.height() + m.top() + m.bottom()};
}

} // namespace lmms::gui
