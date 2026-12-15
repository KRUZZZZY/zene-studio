/*
 * Draggable.cpp
 *
 * Copyright (c) 2025 Lost Robot <r94231/at/gmail/dot/com>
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

#include "Draggable.h"
#include "SimpleTextFloat.h"
#include "interpolation.h"

#include <QPixmap>
#include <QMouseEvent>
#include <QPainter>

namespace lmms::gui
{

Draggable::Draggable(DirectionOfManipulation directionOfManipulation, 
	FloatModel* floatModel, const QPixmap& pixmap, int pointA, int pointB, QWidget* parent)
	: FloatModelEditorBase(directionOfManipulation, parent),
	  m_pixmap(pixmap),
	  m_defaultValPixmap(),
	  m_pointA(pointA),
	  m_pointB(pointB),
	  m_defaultValue(0),
	  m_hasDefaultValPixmap(false)
{
	setModel(floatModel);
	connect(model(), &FloatModel::dataChanged, this, &Draggable::handleMovement);
	handleMovement();
}

QSize Draggable::sizeHint() const
{
	return m_pixmap.size();
}

void Draggable::setPixmap(const QPixmap& pixmap)
{
	m_pixmap = pixmap;
	// paintEvent draws the pixmap into rect(), so the rect follows it: a replacement of another size
	// would otherwise be stretched into the old one and its centre would no longer be the value.
	resize(m_pixmap.size());
	// sizeHint() is the pixmap's size: a layout that owns the handle has to lay it out again.
	updateGeometry();
	// the handle is centred on the model value by its size, so the new one re-centres at once.
	handleMovement();
	update();
}

void Draggable::setDefaultValPixmap(const QPixmap& pixmap, float value)
{
	m_defaultValPixmap = pixmap;
	m_defaultValue = value;
	m_hasDefaultValPixmap = true;
	update();
}

void Draggable::paintEvent(QPaintEvent* event)
{
	Q_UNUSED(event);
	QPainter painter(this);
	
	if (m_hasDefaultValPixmap && model()->value() == m_defaultValue)
	{
		painter.drawPixmap(rect(), m_defaultValPixmap, m_defaultValPixmap.rect());
	}
	else
	{
		painter.drawPixmap(rect(), m_pixmap, m_pixmap.rect());
	}
}

void Draggable::mouseMoveEvent(QMouseEvent* me)
{
	updateInteractionState(me);

	QPoint pPos = mapToParent(me->pos());
	if (currentInteraction() == InteractionType::MouseDrag && pPos != m_lastMousePos && m_pointA != m_pointB)
	{
		float point = (directionOfManipulation() == DirectionOfManipulation::Vertical) ? pPos.y() : pPos.x();
		float progress = (point - m_pointA) / (m_pointB - m_pointA);

		if (progress >= 0 && progress <= 1)
		{
			float newVal = progress * (model()->maxValue() - model()->minValue()) + model()->minValue();
			model()->setValue(newVal);
		}
		else if (progress < 0)
		{
			model()->setValue(model()->minValue());
		}
		else
		{
			model()->setValue(model()->maxValue());
		}

		emit sliderMoved(model()->value());
		m_lastMousePos = pPos;

		showTextFloat();
	}
}

void Draggable::handleMovement()
{
	const float modelRange = model()->maxValue() - model()->minValue();
	if (modelRange == 0.f)
	{
		return;
	}

	float newCoord = std::lerp(m_pointA, m_pointB, (model()->value() - model()->minValue()) / modelRange);
	if (directionOfManipulation() == DirectionOfManipulation::Vertical)
	{
		move(x(), newCoord - m_pixmap.height() / 2.f);
	}
	else if (directionOfManipulation() == DirectionOfManipulation::Horizontal)
	{
		move(newCoord - m_pixmap.width() / 2.f, y());
	}
}

} // namespace lmms::gui
