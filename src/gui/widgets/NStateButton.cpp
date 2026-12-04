/*
 * NStateButton.cpp - implementation of n-state-button
 *
 * Copyright (c) 2005-2006 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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
 

#include <QMouseEvent>

#include "NStateButton.h"


namespace lmms::gui
{


NStateButton::NStateButton( QWidget * _parent ) :
	ToolButton( _parent ),
	m_generalToolTip( "" ),
	m_curState( -1 )
{
	// An activation without a mouse press (QAbstractButton::click() from an accessibility
	// press action or automation, a keyboard Space press) only emits clicked(); advance there too.
	connect(this, &NStateButton::clicked, this, &NStateButton::onClicked);
}




NStateButton::~NStateButton()
{
	while( m_states.size() )
	{
		m_states.erase( m_states.begin() );
	}
}




void NStateButton::addState( const QPixmap & _pm, const QString & _tooltip )
{
	m_states.push_back( qMakePair( _pm, _tooltip ) );
	// first inserted pixmap?
	if( m_states.size() == 1 )
	{
		// and set state to first pixmap
		changeState( 0 );
	}
}




void NStateButton::setGeneralToolTip( const QString & _tooltip )
{
	m_generalToolTip = _tooltip;
	// The general tooltip is the fallback the current state may be showing right now.
	applyStateToolTip();
}

// The one rule for what the button shows and announces: the current state's own tooltip, or the
// general one when that state has none.
void NStateButton::applyStateToolTip()
{
	if( m_curState < 0 || m_curState >= m_states.size() )
	{
		return;
	}

	const QString & stateToolTip = m_states[m_curState].second;
	setToolTip( stateToolTip.isEmpty() ? m_generalToolTip : stateToolTip );
	setAccessibleName( toolTip() ); // R8.5: an icon-only button is announced by what it does
}


void NStateButton::changeState(int state)
{
	if (state >= 0 && state < m_states.size() && state != m_curState)
	{
		m_curState = state;

		applyStateToolTip();
		setIcon(m_states[m_curState].first);

		emit changedState(m_curState);
	}
}

void NStateButton::advanceState()
{
	if (!m_states.empty())
	{
		changeState((m_curState + 1) % m_states.size());
	}
}

void NStateButton::mousePressEvent(QMouseEvent* me)
{
	if (me->button() == Qt::LeftButton && !m_states.empty())
	{
		// Preserve the existing mouse behavior: the state changes at press time.
		advanceState();
	}
	ToolButton::mousePressEvent(me);
}

void NStateButton::mouseReleaseEvent(QMouseEvent* me)
{
	// Suppress the clicked() emitted by the base release handler. Keep this scoped to the
	// handler so a release swallowed while the button is disabled cannot poison a later click.
	m_suppressReleaseClick = true;
	ToolButton::mouseReleaseEvent(me); // emits clicked() when released over the button
	m_suppressReleaseClick = false;
}

void NStateButton::onClicked()
{
	if (m_suppressReleaseClick)
	{
		m_suppressReleaseClick = false;
		return;
	}
	advanceState();
}

} // namespace lmms::gui
