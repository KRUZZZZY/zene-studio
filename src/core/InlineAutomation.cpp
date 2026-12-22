/*
 * InlineAutomation.cpp - class for automating something "inline"
 *
 * Copyright (c) 2008-2010 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include <QDomElement>

#include "InlineAutomation.h"


namespace lmms
{

void InlineAutomation::saveSettings( QDomDocument & _doc,
							QDomElement & _parent )
{
	if( hasAutomation() )
	{
		QDomElement ap = _doc.createElement(
					AutomationClip::classNodeName() );
		QDomElement v = _doc.createElement( nodeName() );
		automationClip()->saveSettings( _doc, v );
		ap.appendChild( v );
		_parent.appendChild( ap );
	}
}




void InlineAutomation::loadSettings( const QDomElement & _this )
{
	QDomNode node = _this.namedItem( AutomationClip::classNodeName() );
	if( node.isElement() )
	{
		node = node.namedItem( nodeName() );
		if( node.isElement() )
		{
			automationClip()->loadSettings(
							node.toElement() );
			return;
		}
	}

	// Reset on absence (cluster new-p9-183): the element carries no automation
	// for this model, so a model loaded in place must not keep the curve it had.
	// Only the clip's points go: the clip object is kept, because an editor or a
	// play handle holds it, and the model stays the clip's registered target. A
	// model that never had a clip is left without one - creating it here would
	// give every control saved without automation a clip of its own.
	if( m_autoClip != nullptr )
	{
		m_autoClip->clear();
	}
}


} // namespace lmms