/*
 * JournallingObject.cpp - implementation of journalling-object related stuff
 *
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "JournallingObject.h"
#include "ConnectionRestoreScope.h"
#include "AutomatableModel.h"
#include "ProjectJournal.h"
#include "Engine.h"

namespace lmms
{


JournallingObject::JournallingObject() :
	SerializingObject(),
	// Engine::projectJournal() is null before Engine::init() and after
	// Engine::destroy() - the destructor below has always guarded for that
	// state, this constructor never did, so any JournallingObject built
	// outside a live engine dereferenced a null journal and died inside
	// ProjectJournal::allocID() (measured: SIGSEGV at lmms::fastRand(),
	// address 0x8, reached from DummyPlugin's constructor through
	// Plugin::instantiate() in SafeStartLoadPathTest - a binary that never
	// runs Engine::init, because it is about the load-time predicate alone).
	// id() 0 means "no journal saw this object": every id allocID() hands out
	// carries EO_ID_MSB (ProjectJournal.cpp), so 0 cannot be mistaken for a
	// registered one, and the destructor's freeID() is skipped for the same
	// reason it was reached here.
	m_id( Engine::projectJournal() != nullptr ? Engine::projectJournal()->allocID( this ) : 0 ),
	m_journalling( true ),
	m_journallingStateStack()
{
}




JournallingObject::~JournallingObject()
{
	// Only an id the journal handed out can be given back. id() 0 means "no
	// journal saw this object" (see the constructor), and freeID( 0 ) is not a
	// no-op: it is reallocID( 0, nullptr ), a plain `m_joIDs[0] = nullptr`, so
	// it writes an entry for an id the journal never allocated into its own
	// table - which is also where a live object that took id 0 through
	// changeID() keeps its registration. An object built before Engine::init()
	// is destroyed after it in exactly this state.
	if( Engine::projectJournal() && id() != 0 )
	{
		Engine::projectJournal()->freeID( id() );
	}
}




void JournallingObject::addJournalCheckPoint()
{
	// No journal outside a live engine (see the constructor): nothing to check in to.
	if( isJournalling() && Engine::projectJournal() != nullptr )
	{
		Engine::projectJournal()->addJournalCheckPoint( this );
	}
}




QDomElement JournallingObject::saveState( QDomDocument & _doc,
							QDomElement & _parent )
{
	if( isJournalling() )
	{
		QDomElement _this = SerializingObject::saveState( _doc, _parent );

		QDomElement journalNode = _doc.createElement( "journallingObject" );
		journalNode.setAttribute( "id", id() );
		journalNode.setAttribute( "metadata", true );
		_this.appendChild( journalNode );

		return _this;
	} else {
		return QDomElement();
	}
}




void JournallingObject::restoreState( const QDomElement & _this )
{
	{
		// Q050-331: a restore states each model's controller connection in full (ConnectionRestoreScope.h).
		const ConnectionRestoreScope restoring;
		SerializingObject::restoreState( _this );
	}

	saveJournallingState( false );

	// THE ID THIS OBJECT WAS SAVED WITH (see this file's saveState): a
	// re-created object - a clip Track::loadTrack deletes and re-creates, any
	// object a project load builds from the file - must keep the journal id
	// every undo step recorded against it names. The writer has always emitted
	// it; this reader looked for a node called "journal", which NOTHING in the
	// tree writes, so the id was dropped in silence and every checkpoint
	// recorded before a Track re-load named a dead object. ProjectJournal::undo()
	// then skipped that step and unwound an OLDER one, so ONE control.undo took
	// back an edit the caller never asked for - measured while fixing the freeze
	// defect in docs/UNDO-BOUNDS.md ("the id a re-load must give back").
	//
	// Defensive against a file that claims an id another live object holds:
	// changeID() is the guard (it refuses and reports), so this cannot make two
	// objects share one id.
	QDomNode node = _this.firstChild();
	while( !node.isNull() )
	{
		if( node.isElement() && node.nodeName() == "journallingObject" )
		{
			const jo_id_t new_id = node.toElement().attribute( "id" ).toInt();
			if( new_id )
			{
				changeID( new_id );
			}
		}
		node = node.nextSibling();
	}

	restoreJournallingState();
}




void JournallingObject::changeID( jo_id_t _id )
{
	// No journal outside a live engine (see the constructor): nothing can be
	// registered there, so the id stays where it is (0 for such an object).
	if( Engine::projectJournal() == nullptr )
	{
		return;
	}

	if( id() != _id )
	{
		JournallingObject * jo = Engine::projectJournal()->
											journallingObject( _id );
		if( jo != nullptr )
		{
			QString used_by = jo->nodeName();
			if( used_by == "automatablemodel" &&
				dynamic_cast<AutomatableModel *>( jo ) )
			{
				used_by += ":" +
					dynamic_cast<AutomatableModel *>( jo )->
								displayName();
			}
			fprintf( stderr, "JO-ID %d already in use by %s!\n",
				(int) _id, used_by.toUtf8().constData() );
			return;
		}

		// The same rule as the destructor: an object that was never registered
		// (id 0) has no id to give back, and freeing 0 would only write the
		// phantom entry into the journal's table for it.
		if( m_id != 0 )
		{
			Engine::projectJournal()->freeID( m_id );
		}
		Engine::projectJournal()->reallocID( _id, this );
		m_id = _id;
	}
}


} // namespace lmms
