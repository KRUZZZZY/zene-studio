/*
 * LcdSpinBox.cpp - class LcdSpinBox, an improved QLCDNumber
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2008 Paul Giblock <pgllama/at/gmail.com>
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

#include <cmath>
#include <QMouseEvent>
#include <QInputDialog>

#include "LcdSpinBox.h"
#include "AccessibleWidgets.h"
#include "KeyboardShortcuts.h"
#include "CaptionMenu.h"
#include "DeprecationHelper.h"


namespace lmms::gui
{

LcdSpinBox::LcdSpinBox( int numDigits, QWidget* parent, const QString& name ) :
	LcdWidget( numDigits, parent, name ),
	IntModelView( new IntModel( 0, 0, 0, nullptr, name, true ), this ),
	m_remainder( 0.f ),
	m_mouseMoving( false ),
	m_lastMousePos(),
	m_displayOffset( 0 )
{
	setFocusPolicy( Qt::TabFocus );  // 0.5.0 (theme 10): Tab reaches it; a click still leaves focus where it was
}




LcdSpinBox::LcdSpinBox( int numDigits, const QString& style, QWidget* parent, const QString& name ) :
	LcdWidget( numDigits, style, parent, name ),
	IntModelView( new IntModel( 0, 0, 0, nullptr, name, true ), this ),
	m_remainder( 0.f ),
	m_mouseMoving( false ),
	m_lastMousePos(),
	m_displayOffset( 0 )
{
	setFocusPolicy( Qt::TabFocus );  // 0.5.0 (theme 10): Tab reaches it; a click still leaves focus where it was
}

void LcdSpinBox::update()
{
	setValue( model()->value() + m_displayOffset );

	QWidget::update();
}



void LcdSpinBox::contextMenuEvent(QContextMenuEvent* event)
{
	CaptionMenu contextMenu(model()->displayName());
	addDefaultActions(&contextMenu);
	contextMenu.exec(QCursor::pos());
}




void LcdSpinBox::mousePressEvent( QMouseEvent* event )
{
	const auto pos = position(event);

	if (event->button() == Qt::LeftButton
		&& !(event->modifiers() & KBD_COPY_MODIFIER)
		&& pos.y() < cellHeight() + 2)
	{
		m_mouseMoving = true;
		m_lastMousePos = globalPosition(event);

		AutomatableModel *thisModel = model();
		if( thisModel )
		{
			thisModel->addJournalCheckPoint();
			thisModel->saveJournallingState( false );
		}
	}
	else
	{
		IntModelView::mousePressEvent( event );
	}
}




void LcdSpinBox::mouseMoveEvent( QMouseEvent* event )
{
	if( m_mouseMoving )
	{
		const auto globalPos = globalPosition(event);
		int dy = globalPos.y() - m_lastMousePos.y();
		if( dy )
		{
			auto fdy = static_cast<float>(dy);
			if( event->modifiers() & Qt::ShiftModifier ) {
				fdy = qBound( -4.f, fdy/4.f, 4.f );
			}
			float floatValNotRounded =
				model()->value() + m_remainder - fdy / 2.f * model()->step<int>();
			float floatValRounded = roundf( floatValNotRounded );
			m_remainder = floatValNotRounded - floatValRounded;
			model()->setValue( floatValRounded );
			emit manualChange();
			m_lastMousePos = globalPos;
		}
	}
}




void LcdSpinBox::mouseReleaseEvent(QMouseEvent*)
{
	if (m_mouseMoving)
	{
		model()->restoreJournallingState();
		m_mouseMoving = false;
	}
}




void LcdSpinBox::wheelEvent(QWheelEvent * we)
{
	if (we->angleDelta().y() == 0 && we->pixelDelta().y() == 0)
	{
		we->ignore();
		return;
	}

	we->accept();
	constexpr int pixelsPerStep = 10;  // one discrete step per 10px of trackpad travel (new-p17-75)
	int steps = 0;
	if (we->angleDelta().y() != 0)
	{
		m_pixelWheelRemainder = 0;
		steps = (we->angleDelta().y() > 0 ? 1 : -1) * (we->inverted() ? -1 : 1);
	}
	else
	{
		const int pixels = we->pixelDelta().y() * (we->inverted() ? -1 : 1);
		if (m_pixelWheelRemainder * pixels < 0) { m_pixelWheelRemainder = 0; }
		m_pixelWheelRemainder += pixels;
		steps = m_pixelWheelRemainder / pixelsPerStep;
		m_pixelWheelRemainder -= steps * pixelsPerStep;
	}
	if (steps == 0) { return; }

	model()->setValue(model()->value() + steps * model()->step<int>());
	emit manualChange();
}

void LcdSpinBox::keyPressEvent(QKeyEvent* event)
{
	// 0.5.0 (theme 10): the arrows step as the wheel does, PageUp/PageDown by ten steps, Home/End go to the
	// ends, Enter asks for a value as a double-click does; other keys pass on.
	const int step = model() != nullptr ? model()->step<int>() : 0;
	switch (a11y::spinKey(event->key(), model(), step, 10.f * step))
	{
		case a11y::SpinKey::Entered: enterValue(); break;
		case a11y::SpinKey::Stepped: emit manualChange(); break;
		default: QWidget::keyPressEvent(event); return;
	}
	event->accept();
}

void LcdSpinBox::mouseDoubleClickEvent( QMouseEvent * )
{
	enterValue();
}

void LcdSpinBox::enterValue()
{
	bool ok;
	int new_val;

	new_val = QInputDialog::getInt(
			this, tr( "Set value" ),
			tr( "Please enter a new value between %1 and %2:" ).
			arg( model()->minValue() ).
			arg( model()->maxValue() ),
			model()->value(),
			model()->minValue(),
			model()->maxValue(),
			model()->step<int>(), &ok );

	if( ok )
	{
		model()->setValue( new_val );
	}
}

} // namespace lmms::gui
